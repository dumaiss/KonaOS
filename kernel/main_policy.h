/* Private boot/launcher policy; launcher remains live after program exits. */
#ifndef KONAOS_MAIN_POLICY_H
#define KONAOS_MAIN_POLICY_H
#include "kos/types.h"

/** Prepare the native runtime from the linked input on the boot stack. */
int kernel_boot_prepare(const uint8_t *input);

uint8_t kernel_boot_drivers(void);
uint8_t kernel_console_handle(void);
int kernel_console_write(const char *line, uint16_t length);
void kernel_boot_launcher(void);
#endif
