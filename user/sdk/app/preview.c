/** Byte-level APP preview checks shared by host authoring and target readers. */
#include "kos/app.h"
#include "kos/errno.h"

/** Reject control bytes in a bounded field, ignoring bytes after its NUL. */
static uint8_t text_valid(const uint8_t *field, uint8_t length)
{
	while (length-- && *field) {
		if (*field < 32u || *field == 127u) return 0u;
		++field;
	}
	return 1u;
}

/** Validate local fields only. The icons have independent fallbacks. */
int app_preview_check(const uint8_t *record)
{
	uint8_t i;

	if (!record || record[0] != 'K' || record[1] != 'A' ||
	    record[2] != 'P' || record[3] != 'P' || record[4] != 1u ||
	    record[5] > APP_EXCLUSIVE || record[6] || record[7]) return -KRES_E_BAD;
	for (i = 216u; i < APP_ICON_SMALL; ++i) {
		if (record[i]) return -KRES_E_BAD;
	}
	if (!text_valid(record + APP_INFO_NAME, APP_INFO_NAME_BYTES) ||
	    !text_valid(record + APP_INFO_VERSION, APP_INFO_VERSION_BYTES) ||
	    !text_valid(record + APP_INFO_AUTHOR, APP_INFO_AUTHOR_BYTES) ||
	    !text_valid(record + APP_INFO_DESCRIPTION, APP_INFO_DESCRIPTION_BYTES))
		return -KRES_E_BAD;
	return 0;
}
