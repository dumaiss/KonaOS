/* Private selector and calling contract of the nucleus service group. */
#ifndef KONAOS_KERNEL_SERVICE_H
#define KONAOS_KERNEL_SERVICE_H

#include "kos/types.h"

#define KOS_SERVICE_IPC_CAPTURE 0xFDu
#define KOS_SERVICE_RT_BOOT 0xFEu
#define KOS_SERVICE_RT_RELEASE_PROCESS 0xFFu

/**
 * Invoke the linked diagnostic and RT group from a system foreground stack.
 * Public selectors borrow a block in the installed caller page zero. The
 * private RT boot selector ignores its argument and the release selector
 * takes a process ID. Return zero after dispatch or a negative admission
 * error before a body runs. Returning paths restore CODE, SP and IFF.
 */
int kos_service_invoke(uint8_t selector, uint16_t argument);

/** True when only the personality service activation remains and can be abandoned. */
uint8_t kos_service_can_abandon(void);

/** Retire the service activation from fixed CODE and transfer to the takeover map. */
void kos_service_personality_switch(const uint8_t *pages, uint16_t entry);

#endif
