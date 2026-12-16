/* Driver boot-tier fixture. Runs once during driver initialization and
 * records execution in its private BSS for the replay to inspect. */

#include "ipc_test.h"

void ipc_vfs_boot(void);

uint16_t ipc_vfs_boot_runs;
uint8_t ipc_vfs_boot_magic;

void ipc_vfs_boot(void)
{
	ipc_vfs_boot_runs = (uint16_t)(ipc_vfs_boot_runs + 1u);
	ipc_vfs_boot_magic = IPC_BOOT_MAGIC;
}
