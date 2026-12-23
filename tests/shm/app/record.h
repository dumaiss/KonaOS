/* Test-only shared result record for real-shell / standalone-SDBench
 * integration tests. Both EXEs are little-endian with 16-bit int.
 * One writer at a time, serialized by synchronous EXEC. No pointer crosses.
 */
#ifndef SHM_APP_RECORD_H
#define SHM_APP_RECORD_H

#include "kos.h"
#include "kos/errno.h"
#include "zones.h"

#define SD_KEY "SD.TEST"
#define SD_PAGE 8192u
#define SD_MAGIC 0x53u
#define SD_VERSION 1u

/* Test-only consumer modes written by the shell adapter into record->mode. */
#define SD_MODE_NORMAL     0u
#define SD_MODE_LEAK       1u /* deliver result, skip vclose/xfree */
#define SD_MODE_PARTIAL    2u /* write body fields, exit before complete=1 */
#define SD_MODE_INJ_CLOSE  3u /* inject one vclose failure, verify resume */
#define SD_MODE_INJ_FREE   4u /* inject one xfree failure, verify resume */

/* Linked marker symbol the simulator replay stops at. */
#define MARK(symbol) __asm__("\t_" #symbol " == .\n\tnop")

struct sd_record {
	unsigned char magic;
	unsigned char version;
	unsigned char length;
	unsigned char ready;
	unsigned int sequence;
	unsigned char mode;
	unsigned char reserved;
	unsigned int echo;
	uint32_t size;
	unsigned int first;
	unsigned int second;
	unsigned char complete;
	unsigned char pad;
};

#if defined(__SDCC)
_Static_assert(sizeof(struct sd_record) == 20u, "sd_record packing");
#endif

#endif /* SHM_APP_RECORD_H */
