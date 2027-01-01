/** Per-plane APP icon validation. */
#include "kos/app.h"

/** A bit outside 0x33 in either nibble exceeds the existing grey palette. */
uint8_t app_icon_check(const uint8_t *pixels, uint16_t bytes)
{
	uint8_t nonzero = 0u;

	if (!pixels) return 0u;
	while (bytes--) {
		uint8_t pair = *pixels++;
		if (pair & 0xCCu) return 0u;
		nonzero |= pair;
	}
	return nonzero != 0u;
}
