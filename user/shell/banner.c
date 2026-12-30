/** The shell owns the banner and its packed logo. Later terminal editing
 * and scrolling may overwrite any part of the artwork. */
#include "kos.h"
#include "diag.h" /* the SDK diag wrappers */
#include "kos/version.h"

#include "shell.h"
#include "logo.h"

/* The logo's top-left corner in the page-zero bitmap (the canvas
 * mock-up's placement): x in pixels (even: two pixels per byte), y in
 * lines from the terminal's row 0, which the console reset puts at
 * bitmap line 0. */
#define BANNER_LOGO_X       8u
#define BANNER_LOGO_Y       10u

/* Cursor addresses (ANSI CUP, 1-based).  The text columns line up with
 * the logo: 16 cells = 96 pixels clears the 87-pixel logo width. */
#define BANNER_TITLE_POS     "\x1b[3;17H"
#define BANNER_VERSION_POS   "\x1b[5;17H"
#define BANNER_IOC_POS       "\x1b[6;17H"
#define BANNER_COPYRIGHT_POS "\x1b[8;17H"
#define BANNER_PROMPT_POS    "\x1b[11;1H"

static const char banner_months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";

/* `__DATE__` ("Oct 20 2026") as the ISO "YYYY-MM-DD" of the canvas. */
static void shell_build_date(char out[11])
{
	const char *date = __DATE__;
	unsigned int month = 0u;
	unsigned int tens;
	unsigned int index;

	for (index = 0u; index < 12u; ++index) {
		if (date[0] == banner_months[index * 3u] &&
		    date[1] == banner_months[index * 3u + 1u] &&
		    date[2] == banner_months[index * 3u + 2u]) {
			month = index + 1u;
			break;
		}
	}
	tens = month >= 10u ? 1u : 0u;
	out[0] = date[7];
	out[1] = date[8];
	out[2] = date[9];
	out[3] = date[10];
	out[4] = '-';
	out[5] = (char)('0' + tens);
	out[6] = (char)('0' + (month - 10u * tens));
	out[7] = '-';
	out[8] = date[4] == ' ' ? '0' : date[4];
	out[9] = date[5];
	out[10] = '\0';
}

/** Draw through the active console graphics context. A remote display
 * declines the first row and retains just the textual banner. */
static void shell_logo_blit(void)
{
    unsigned int row;
    for (row = 0; row < KONAOS_LOGO_HEIGHT; ++row) {
        if (console_bitmap(BANNER_LOGO_X, BANNER_LOGO_Y + row,
                           konaos_logo + row * KONAOS_LOGO_ROW_BYTES,
                           KONAOS_LOGO_ROW_BYTES) < 0) break;
    }
}

/* The ABI of the programs that the running kernel starts, from its
 * system-info record, or -1 when it does not answer. */
static int shell_abi_level(void)
{
	struct kos_diag_system_info info;

	if (diag_system_info(&info) != KOS_DIAG_SYSTEM_INFO_SIZE) {
		return -1;
	}
	return (int)info.abi;
}

/* "<label> <level>", or "<label> unknown". */
static void shell_banner_level(const char *label, int level)
{
	console_puts(label);
	if (level < 0) {
		console_puts("unknown");
	} else {
		printf("%d", level);
	}
}

void shell_banner(void)
{
	char date[11];

	shell_build_date(date);
	console_puts(BANNER_TITLE_POS "KonaOS v" KOS_VERSION " (build date: ");
	console_puts(date);
	console_puts(")");
	shell_banner_level(BANNER_VERSION_POS "ABI version ", shell_abi_level());
	shell_banner_level(BANNER_IOC_POS "IOC version ", diag_ioc_firmware());
	console_puts(BANNER_COPYRIGHT_POS
		     "Copyright (C) Sebastien Dumais 2026");
	console_puts(BANNER_PROMPT_POS);
	/* The text lines complete before the logo's VRAM writes. */
	(void)console_flush();
	shell_logo_blit();
}
