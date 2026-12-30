/* Private selector and calling contract of the nucleus service group. */
#ifndef KONAOS_KERNEL_SERVICE_H
#define KONAOS_KERNEL_SERVICE_H

#include "kos/types.h"

#define KOS_SERVICE_ORIGIN_SET 0xFBu
#define KOS_SERVICE_PUBLISH 0xFCu
#define KOS_SERVICE_FINISH 0xFDu
#define KOS_SERVICE_CHOOSE 0xFAu
#define KOS_SERVICE_INPUT 0xF9u
#define KOS_SERVICE_ROOT_SHELL 0xF8u
#define KOS_SERVICE_RT_BOOT 0xFEu
#define KOS_SERVICE_RT_RELEASE_PROCESS 0xFFu

/**
 * Private movable process state. Origin set borrows fixed PATH input B.
 * Publish and finish take a slot. Choose selects a ready process or idle.
 * RT release invalidates the released slot. Public EXEC_ORIGIN returns
 * length or negative errno. All calls require services CODE and DATA.
 */
int kos_process_service(uint8_t selector, uint16_t argument);

/**
 * Invoke the linked diagnostic, process and RT group from a system foreground stack.
 * Public selectors borrow a block in the installed caller page zero. The
 * private RT boot selector ignores its argument and the release selector
 * takes a process ID. Process operations return their own result. Others return zero or a negative admission
 * error before a body runs. Returning paths restore CODE, SP and IFF.
 */
int kos_service_invoke(uint8_t selector, uint16_t argument);

/** True when only the personality service activation remains and can be abandoned. */
uint8_t kos_service_can_abandon(void);

/** Retire the service activation from fixed CODE and transfer to the takeover map. */
void kos_service_personality_switch(const uint8_t *pages, uint16_t entry);

#endif
