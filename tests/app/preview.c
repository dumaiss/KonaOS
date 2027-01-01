/** Exercise the exact portable preview predicates independent of the catalog. */
#include <assert.h>
#include <string.h>

#include "kos/app.h"

int main(void)
{
	uint8_t record[APP_INFO_SIZE] = { 'K', 'A', 'P', 'P', 1 };
	uint8_t *small = record + APP_ICON_SMALL;
	uint8_t *desktop = record + APP_ICON_DESKTOP;

	memset(record + APP_INFO_NAME, 0x82, APP_INFO_NAME_BYTES);
	assert(app_preview_check(record) == 0);
	assert(!app_icon_check(small, APP_ICON_SMALL_BYTES));
	assert(!app_icon_check(desktop, APP_ICON_DESKTOP_BYTES));
	small[0] = 0x32;
	desktop[0] = 0x04;
	assert(app_icon_check(small, APP_ICON_SMALL_BYTES));
	assert(!app_icon_check(desktop, APP_ICON_DESKTOP_BYTES));
	assert(app_preview_check(record) == 0);
	record[APP_INFO_TYPE] = APP_EXCLUSIVE;
	assert(app_preview_check(record) == 0);
	record[APP_INFO_TYPE] = APP_EXCLUSIVE + 1u;
	assert(app_preview_check(record) == -KRES_E_BAD);
	record[APP_INFO_TYPE] = 0;
	record[APP_INFO_DESCRIPTION + 1] = 0x1F;
	assert(app_preview_check(record) == 0);
	record[APP_INFO_DESCRIPTION] = 'A';
	assert(app_preview_check(record) == -KRES_E_BAD);
	record[APP_INFO_DESCRIPTION] = 0;
	record[216] = 1;
	assert(app_preview_check(record) == -KRES_E_BAD);
	return 0;
}
