#include <kos.h>

uint16_t extent_first(uint16_t word) __banked
{
	return word ^ 0xC409u;
}
