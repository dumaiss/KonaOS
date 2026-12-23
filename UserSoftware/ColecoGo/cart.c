/* A data-only CODE segment. No pointer survives the matching LEAVE. */
#include "kos.h"
uint8_t cart[0x8000u];
