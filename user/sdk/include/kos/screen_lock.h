/**
 * screen_lock.h: drawing beside the desktop's menu bar. Only the SDK's terminal
 * and KView need this. Hold the screen for one short piece of drawing at a
 * time, with the command engine idle before the end.
 */

#ifndef KOS_SDK_SCREEN_LOCK_H
#define KOS_SDK_SCREEN_LOCK_H

#include "kos/types.h"
#include "kos/screen.h"

/** Take the lock if it is free. Return one, or zero without waiting. */
unsigned char kos_screen_try(void);
/** For the program in front: sleep until the lock is free and KView does not
 * want it. A holder that has ended keeps it for about a second. */
void kos_screen_take(void);
#define kos_screen_give() (KOS_SCREEN->lock = 1u)

#endif /* KOS_SDK_SCREEN_LOCK_H */
