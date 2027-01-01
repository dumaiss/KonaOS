/* Shared by the publication clients. tests/test_shm_sdk.py copies this
 * directory beside an unpacked SDK and builds it with nothing else. */
#include "kos.h"
#include "kos/errno.h"
#include "zones.h"

#define PAGE 8192u
/* A linked symbol the replay stops at. An assignment, unlike a label, keeps
 * the assembler's local labels in scope. */
#define MARK(symbol) __asm__("\t_" #symbol " == .\n\tnop")
#define REQUIRE(expr) do { if (!(expr)) return __LINE__; } while (0)
