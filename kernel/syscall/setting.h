/* Settings in flash page 3Eh (abi/kos/setting.h). */
#ifndef KONAOS_KERNEL_SETTING_H
#define KONAOS_KERNEL_SETTING_H

#include "kos/types.h"

/** One request from the block at address, in the caller's low window. Returns
 * the value for HL or a negative errno. Runs in the service group. */
int kos_setting(uint16_t address);

/** One when the setting "root" is "shell". For the boot, no caller needed. */
uint8_t kos_setting_root_shell(void);

#endif
