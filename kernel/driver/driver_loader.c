/* Install linked driver bindings from checked recovery-store records. */
#include "mod.h"
#include "kos/errno.h"
#include "kernel.h"
#include "memory.h"
#include "kernel/ipc/ipc.h"
#include "kernel/vfs/nucleus_policy.h"

/** Completion latch. A failed boot retains earlier installations. */
static uint8_t driver_loader_ran;

/**
 * Emit one loader error line with optional borrowed name and result-class
 * text. Printing is best effort; result is not changed and no resources are
 * rolled back.
 */
static void driver_fail(const uint8_t *name, int result)
{
	early_console_puts("driver loader: ");
	if (name != (const uint8_t *)0) {
		early_console_puts((const char *)name);
		early_console_puts(": ");
	}
	if (result == MOD_ENOENT) {
		early_console_puts("no image");
	} else if (result == MOD_ENOSPC) {
		early_console_puts("endpoint");
	} else if (result == MOD_EBUSY) {
		early_console_puts("publication");
	} else {
		early_console_puts("invalid");
	}
	early_console_puts("\r\n");
}

/** Read one record onto the stable boot stack and advance its offset on success. */
static int driver_record(const romfs_file_t *file, uint16_t *at,
			 void *record, uint16_t size)
{
	if (romfs_read(file, *at, record, size) != (int)size) {
		return MOD_EFORMAT;
	}
	*at = (uint16_t)(*at + size);
	return MOD_OK;
}

/** Check exact metadata extent and all initializer addresses before publishing. */
static int driver_read_header(const romfs_file_t *file, struct mod_header *header)
{
	uint16_t publication_bytes;
	uint16_t size;

	if (romfs_read(file, 0u, header, MOD_HEADER_SIZE) != (int)MOD_HEADER_SIZE ||
	    header->magic[0] != MOD_MAGIC_0 || header->magic[1] != MOD_MAGIC_1 ||
	    header->magic[2] != MOD_MAGIC_2 || header->magic[3] != MOD_MAGIC_3 ||
	    header->endpoint_count == 0u || header->endpoint_count > MOD_MAX_ENDPOINTS ||
	    header->dependency_count > MOD_MAX_DEPENDENCIES ||
	    header->publication_count > MOD_MAX_PUBLICATIONS ||
	    header->bulk > IPC_BULK_FONT ||
	    (header->bulk == IPC_BULK_NONE) != (header->bulk_size == 0u) ||
	    (header->bulk == IPC_BULK_CACHE && header->bulk_size > 3u * KOS_DAT_PAGE_SIZE) ||
	    (header->bulk == IPC_BULK_FONT && header->bulk_size > KOS_DAT_PAGE_SIZE)) {
		return MOD_EFORMAT;
	}
	publication_bytes = (uint16_t)((header->publication_count << 4) +
				       (header->publication_count << 2));
	size = (uint16_t)(MOD_HEADER_SIZE + MOD_GENERATION_SIZE + (header->endpoint_count << 3) +
			  (header->dependency_count << 2) + publication_bytes);
	if (file->size != (uint32_t)size ||
	    (header->boot_entry != MOD_NO_ENTRY &&
	     !ipc_driver_binding_valid(header->boot_entry, header->binding)) ||
	    (header->init_entry != MOD_NO_ENTRY &&
	     !ipc_driver_binding_valid(header->init_entry, header->binding))) {
		return MOD_EFORMAT;
	}
	return MOD_OK;
}

/** Resolve a metadata dependency against the endpoints already installed. */
static uint8_t driver_dependency_valid(const struct mod_dependency *dependency)
{
	const struct ipc_ep_meta *provider;

	if (dependency->number == 0u) {
		return 1u;
	}
	if (dependency->number > MOD_MAX_IMAGES ||
	    ipc_endpoint_flags((uint8_t)dependency->number) == 0u) {
		return 0u;
	}
	provider = &ipc_ep_meta[dependency->number];
	return provider->class == dependency->class &&
		provider->instance == dependency->instance;
}

/**
 * Install one admitted driver's endpoints, dependencies and publications.
 * The host report has bound each entry to its actual CODE and DATA provider.
 * Endpoint installation checks backing for the shared bulk extent before
 * publishing a row. Boot and init run only after these installations succeed.
 * A failed required driver exits boot with prior records retained.
 */
static int driver_load_image(const romfs_file_t *file)
{
	struct mod_header header;
	struct ipc_endpoint_record record;
	uint16_t at = MOD_HEADER_SIZE;
	uint8_t index;
	int result = driver_read_header(file, &header);

	if (result != MOD_OK) {
		return result;
	}
	record.binding = header.binding;
	record.bulk = header.bulk;
	record.bulk_size = header.bulk_size;
	for (index = 0u; index < header.endpoint_count; ++index) {
		struct mod_endpoint endpoint;

		if (driver_record(file, &at, &endpoint, MOD_ENDPOINT_SIZE) != MOD_OK ||
		    endpoint.number == 0u || endpoint.number > MOD_MAX_IMAGES ||
		    (endpoint.flags & MOD_EP_REGISTER) == 0u ||
		    endpoint.flags & ~(MOD_EP_REENTRANT | MOD_EP_RELEASE | MOD_EP_EVENTS |
				       MOD_EP_REGISTER)) {
			return MOD_EFORMAT;
		}
		record.class = endpoint.class;
		record.instance = endpoint.instance;
		record.version = endpoint.version;
		record.flags = endpoint.flags;
		record.number = (uint8_t)endpoint.number;
		record.entry = endpoint.dispatch;
		result = ipc_install_endpoint(&record);
		if (result != MOD_OK) {
			return result;
		}
	}
	for (index = 0u; index < MOD_MAX_DEPENDENCIES; ++index) {
		uint8_t number = 0u;

		if (index < header.dependency_count) {
			struct mod_dependency dependency;

			if (driver_record(file, &at, &dependency, MOD_DEPENDENCY_SIZE) != MOD_OK ||
			    !driver_dependency_valid(&dependency)) {
				return MOD_EFORMAT;
			}
			number = (uint8_t)dependency.number;
		}
		kos_driver_deps[index] = number;
	}
	for (index = 0u; index < header.publication_count; ++index) {
		struct mod_publication publication;

		if (driver_record(file, &at, &publication, MOD_PUBLICATION_SIZE) != MOD_OK ||
		    publication.flags != 0u || publication.name[15] != '\0') {
			return MOD_EFORMAT;
		}
		if (kos_vfs_invoke(KOS_VFS_POLICY_PUBLISH, (uint16_t)&publication) < 0) {
			return MOD_EBUSY;
		}
	}
	return ipc_driver_initialize(record.number, header.boot_entry, header.init_entry);
}

/** Install the selected recovery records in order, then latch successful completion. */
int driver_load_all(const char *manifest_name)
{
	romfs_file_t manifest;
	romfs_file_t file;
	char name[KOS_DRIVER_MANIFEST_ENTRY];
	uint16_t length;
	uint16_t at = 0u;
	int result;

	if (driver_loader_ran) {
		return MOD_OK;
	}
	if (manifest_name == 0 || romfs_lookup_ci(manifest_name, &manifest) != 0 ||
	    manifest.flags != ROMFS_FLAG_DATA || manifest.size == 0u ||
	    manifest.size > (uint32_t)(KOS_DRIVER_MANIFEST_ENTRY * MOD_MAX_IMAGES)) {
		driver_fail(0, MOD_EFORMAT);
		return MOD_EFORMAT;
	}
	length = (uint16_t)manifest.size;
	while (length >= KOS_DRIVER_MANIFEST_ENTRY) {
		length = (uint16_t)(length - KOS_DRIVER_MANIFEST_ENTRY);
	}
	if (length != 0u) {
		driver_fail(0, MOD_EFORMAT);
		return MOD_EFORMAT;
	}
	while (at < (uint16_t)manifest.size) {
		if (driver_record(&manifest, &at, name, KOS_DRIVER_MANIFEST_ENTRY) != MOD_OK ||
		    name[KOS_DRIVER_MANIFEST_ENTRY - 1u] != '\0') {
			driver_fail(0, MOD_EFORMAT);
			return MOD_EFORMAT;
		}
		if (romfs_lookup_ci(name, &file) != 0 || file.flags != ROMFS_FLAG_MOD) {
			result = MOD_ENOENT;
		} else {
			result = driver_load_image(&file);
		}
		if (result != MOD_OK) {
			driver_fail((const uint8_t *)name, result);
			return result;
		}
	}
	driver_loader_ran = 1u;
	return MOD_OK;
}
