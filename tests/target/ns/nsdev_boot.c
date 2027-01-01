/* Driver boot-tier fixture. Runs once during driver initialization and
 * records execution in its private BSS for the replay to inspect. */

#include "kos/types.h"
#include "ns_test.h"

void nsdev_boot(void);

uint16_t nsdev_boot_runs;

void nsdev_boot(void)
{
	nsdev_boot_runs = (uint16_t)(nsdev_boot_runs + 1u);
}
