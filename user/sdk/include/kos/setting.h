/**
 * setting.h: small values that survive a reset, in the flash of the machine.
 * For what a user sets once and expects to find again. Every write stops the
 * whole system for some 20 ms and wears the flash a little, so write when the
 * user confirms, not while a slider moves. An unchanged value costs nothing.
 */

#ifndef KOS_SDK_SETTING_H
#define KOS_SDK_SETTING_H

#include "kos/types.h"
#include "kos/setting.h"

/** Read a setting into size bytes. Return the size of its value, which can
 * be larger than size, or a negative errno: -KOS_ENOENT if it is not set.
 * A value has no NUL of its own. */
int setting_get(const char *name, void *value, unsigned char size);
/** Set it to 1 to 64 bytes. The name has 1 to 15 characters; begin it with
 * the name of your program, such as "edit.tabs". Return 0 or a negative
 * errno, and then the old value stays. After a power failure there is the
 * old value or the new one. */
int setting_set(const char *name, const void *value, unsigned char size);
/** Remove it. -KOS_ENOENT if it is not set. */
int setting_delete(const char *name);
/** Store the name of the index-th setting, from 0 on, in 16 bytes. Return 0,
 * or -KOS_ENOENT behind the last. A write can change the order. */
int setting_name(unsigned char index, char *name);
/** The program for a kind of document is the setting "open.TXT", with the
 * complete path of an EXE or APP as its value. Store the name of that setting
 * for a file, or for a bare ending such as ".txt", in 16 bytes. Return zero,
 * or -KOS_ENOENT if the name has no ending of 1 to 3 characters. */
int setting_opener(const char *file, char *name);

#endif /* KOS_SDK_SETTING_H */
