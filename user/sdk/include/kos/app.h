/** Sealed APP v1 metadata and launch helpers. Link app:kres. */
#ifndef KOS_SDK_APP_H
#define KOS_SDK_APP_H

#include "kos/kres.h"

#define APP_INFO_SIZE 512u
#define APP_INFO_RECORD 1u
/** How the program wants to run on the desktop. Zero, the value of all older
 * APPs, and any type that the desktop does not support run full screen. */
#define APP_INFO_TYPE 5u
#define APP_KVIEW 1u     /* windows on the desktop */
#define APP_TUI 2u       /* text screen */
#define APP_CLI 3u       /* command line */
#define APP_NULL 4u      /* no display at all, beside the desktop */
#define APP_EXCLUSIVE 5u /* alone on the machine, the others stand still */
#define APP_INFO_NAME 8u
#define APP_INFO_NAME_BYTES 32u
#define APP_INFO_VERSION 40u
#define APP_INFO_VERSION_BYTES 16u
#define APP_INFO_AUTHOR 56u
#define APP_INFO_AUTHOR_BYTES 32u
#define APP_INFO_DESCRIPTION 88u
#define APP_INFO_DESCRIPTION_BYTES 128u
#define APP_ICON_SMALL 226u
#define APP_ICON_SMALL_BYTES 30u
#define APP_ICON_DESKTOP 256u
#define APP_ICON_DESKTOP_BYTES 256u

/** Physical EXEC.Z80 range for immediate bounded launch of the same path. */
struct app_extent {
	uint32_t base;
	uint32_t length;
	uint8_t type; /* APP_KVIEW ... or zero, set by app_resolve */
};

/**
 * Validate identity, format version, zero reserved fields and bounded CP850
 * text in a readable 512-byte preview. Return zero or -KRES_E_BAD. This is
 * a local preview check and does not inspect the container or its catalog.
 */
int app_preview_check(const uint8_t *record);

/**
 * Return one for a nonblank packed icon with only palette indices 0–3.
 * Return zero for a missing or invalid icon. Pass one plane's byte count
 * and a readable buffer of that size. Check the two planes independently.
 */
uint8_t app_icon_check(const uint8_t *pixels, uint16_t bytes);

/**
 * Validate a current sealed APP through the already installed KRES adapter.
 * Custom adapters must honor the literal-read request in kres_io.open.
 * Borrow a nonempty path of at most 127 bytes plus NUL and a writable result.
 * On success close the reader and report the EXEC.Z80 extent. A refusal
 * leaves the result untouched. ENOENT and ENODEV indicate initial provider
 * open failure. Later provider absence becomes ESTALE. Malformed structure
 * or missing required entries give -KRES_E_BAD. Use the same unchanged path
 * and call the bounded loader promptly. A valid same-path replacement can
 * race between close and EXEC. Foreground and serialized.
 */
int app_resolve(const char *path, struct app_extent *result);

/**
 * The same for the desktop. An APP can have a second program, KVIEW.Z80, with
 * windows. Then this is the one that the desktop starts, and the type is
 * APP_KVIEW. The shell runs EXEC.Z80 in any case.
 */
int app_resolve_desktop(const char *path, struct app_extent *result);

/**
 * Open the running process's canonical origin as a verified sealed APP.
 * Install the KRES adapter before this call. Container storage is caller
 * owned, stable at one address and must not already hold an open descriptor.
 * On success close it with kres_close after the last resource borrow ends.
 * Refusal retains no new reader. Provider errors, absence or -KRES_E_BAD
 * can follow a moved, removed or incompatible origin. CWD and filename
 * suffix are irrelevant. Keep mutable saves in separate files.
 */
int app_open_self(kres_container *container);

#endif
