#include <kos.h>

uint16_t extent_second(uint16_t word) __banked
{
	return word + 0x1257u;
}
