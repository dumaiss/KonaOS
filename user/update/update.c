/* kflash and kboot: give the machine to another KonaOS (docs/loader.md).
 *
 * Both read an image from a file, check it completely, ask, and end this
 * KonaOS with a personality takeover. mover.asm then brings the pages of the
 * image together. kboot starts it there, from RAM. kflash enters the boot
 * loader, which writes it to flash with the same code as its command F.
 *
 * Until the takeover nothing has changed, and every refusal simply ends the
 * program. */

#include "kos.h"
#include "diag.h"
#include "memory.h"

#if UPDATE_FLASH
#define NAME "kflash"
#else
#define NAME "kboot"
#endif

#define PAGE      0x2000u
#define BUFFER    0x1000u
#define PER_PART  KOS_PERSONALITY_PAGES
#define PARTS     ((KOS_IMAGE_MAX_PAGES + PER_PART - 1u) / PER_PART)
#define LIST_AT   0x0400u          /* mover.asm MOVER_LIST */
#define HEADER    (buffer + KOS_IMAGE_HEADER)

extern const unsigned char mover_start[], mover_end[];
unsigned mover_crc(const unsigned char *data, unsigned crc);

/* The high byte of the table's address, for mover_crc. */
unsigned char mover_table;

static unsigned char room[BUFFER + 0x300u];
static unsigned char *buffer, *table;
static unsigned parts[PARTS];
static struct {
	unsigned char target, count;
	unsigned char pages[PARTS * PER_PART];
} plan;
static struct kos_personality_page rows[KOS_PERSONALITY_PAGES];

static int refuse(const char *why)
{
	printf(NAME ": %s\r\n", why);
	return 1;
}

static void make_table(void)
{
	unsigned n = 0u, value;
	unsigned char bit;

	buffer = (unsigned char *)(((unsigned)room + 0xFFu) & 0xFF00u);
	table = buffer + BUFFER;
	mover_table = (unsigned char)((unsigned)table >> 8);
	do {
		value = n << 8;
		for (bit = 8u; bit != 0u; --bit) {
			value = (value & 0x8000u) ? (value << 1) ^ 0x1021u
						  : value << 1;
		}
		table[n] = (unsigned char)(value >> 8);
		table[n + 0x100u] = (unsigned char)value;
	} while (++n != 0x100u);
}

/* Read the file into objects of eight pages. Its checksum runs along. */
static int load(int file, unsigned char pages)
{
	unsigned crc = 0xFFFFu, wanted = 0u, offset, at;
	unsigned char page, half, part = 0u, units;
	int handle = 0;

	for (page = 0u; page != pages; ++page) {
		if ((page & (PER_PART - 1u)) == 0u) {
			units = (unsigned char)(pages - page);
			if (units > PER_PART) {
				units = PER_PART;
			}
			handle = xalloc(units, KOS_XMEM_FLAG_UNITS);
			if (handle < 0) {
				console_puts("\r\n");
				return refuse("not enough free memory. "
					      "End other programs first.");
			}
			parts[part++] = (unsigned)handle;
		}
		for (half = 0u; half != 2u; ++half) {
			/* The first block was read for the header. */
			if ((page | half) != 0u) {
				for (at = 0u; at != BUFFER; ) {
					int got = read((unsigned)file,
						       buffer + at,
						       BUFFER - at);
					if (got <= 0) {
						console_puts("\r\n");
						return refuse("read error");
					}
					at += (unsigned)got;
				}
			} else {
				wanted = *(unsigned *)(HEADER + KOS_IMAGE_CRC);
			}
			at = (page | half) != 0u ? 0u : 0x100u;
			for (; at != BUFFER; at += 0x100u) {
				crc = mover_crc(buffer + at, crc);
			}
			offset = (unsigned)(page & (PER_PART - 1u)) * PAGE +
				 (half ? BUFFER : 0u);
			if (xwrite((unsigned)handle, offset, buffer, BUFFER) !=
			    (int)BUFFER) {
				console_puts("\r\n");
				return refuse("memory error");
			}
		}
		putchar('.');
		console_flush();
	}
	console_puts("\r\n");
	return crc == wanted ? 0 : refuse("the checksum is wrong. "
					  "Copy the file again.");
}

/* The physical pages of the image, in its order. Returns the first page of
 * the running KonaOS, or a negative errno. */
static int find_pages(unsigned char pages)
{
	unsigned char page, n;
	int first = 0;

	for (page = 0u; page < pages; page += PER_PART) {
		for (n = 0u; n != PER_PART; ++n) {
			rows[n].handle = parts[page / PER_PART];
			/* A short last part repeats its first page. */
			rows[n].page = page + n < pages ? n : 0u;
		}
		first = personality_pages(rows, plan.pages + page);
		if (first < 0) {
			return first;
		}
	}
	return first;
}

int main(int argc, char **argv)
{
	struct kfs_stat info;
	unsigned char pages, n;
	unsigned size = (unsigned)(mover_end - mover_start);
	char label[KOS_IMAGE_CHECK - KOS_IMAGE_LABEL + 1u];
	int file, level, stub, key;

	if (argc != 1) {
		console_puts("usage: " NAME " FILE\r\n");
#if UPDATE_FLASH
		console_puts("Replaces the installed KonaOS with the one in FILE.\r\n");
#else
		console_puts("Starts the KonaOS in FILE from RAM. "
		     "A reset returns to the installed one.\r\n");
#endif
		return 2;
	}
	if (stat(argv[0], &info) != 0 ||
	    (file = open(argv[0], KFS_O_READ)) < 0) {
		return refuse("cannot open the file");
	}
	make_table();
	if (read((unsigned)file, buffer, BUFFER) != (int)BUFFER ||
	    memcmp(HEADER, "KonaOS\1", 7u) != 0 ||
	    mover_crc(buffer, 0xFFFFu) != 0u) {
		return refuse("this is not a KonaOS image");
	}
	pages = HEADER[KOS_IMAGE_PAGES];
	if (pages == 0u || pages > KOS_IMAGE_MAX_PAGES ||
	    info.size != (unsigned long)pages * PAGE) {
		return refuse("the file is not complete");
	}
	memcpy(label, HEADER + KOS_IMAGE_LABEL, sizeof(label) - 1u);
	label[sizeof(label) - 1u] = '\0';
	printf("KonaOS %u.%u.%u %s, %u pages\r\n",
	       HEADER[KOS_IMAGE_VERSION], HEADER[KOS_IMAGE_VERSION + 1u],
	       HEADER[KOS_IMAGE_VERSION + 2u], label, pages);

	level = diag_ioc_firmware();
	if (level < 0 || (unsigned)level < HEADER[KOS_IMAGE_IOC_LEVEL]) {
		printf(NAME ": it needs IOC firmware %u, this machine has %d. "
		       "Update the IOC first.\r\n",
		       HEADER[KOS_IMAGE_IOC_LEVEL], level < 0 ? 0 : level);
		return 1;
	}
	if (load(file, pages) != 0) {
		return 1;
	}
	(void)close((unsigned)file);

	level = find_pages(pages);
	stub = xalloc(1u, KOS_XMEM_FLAG_UNITS);
	if (level < 0 || stub < 0) {
		return refuse("not enough free memory. End other programs first.");
	}
	plan.count = pages;
#if UPDATE_FLASH
	if (level == 0) {
		return refuse("this machine has no boot loader in flash");
	}
	plan.target = 0u;
	console_puts("This replaces the installed KonaOS and ends every program. "
	     "Unsaved work is lost.\r\n");
#else
	plan.target = KOS_IMAGE_RAM;
	console_puts("This ends every program. Unsaved work is lost.\r\n"
	     "A reset returns to the installed KonaOS.\r\n");
#endif
	console_puts("Go on? Y/N ");
	console_flush();
	key = getchar();
	console_puts("\r\n");
	if (key != 'y' && key != 'Y') {
		return 1;
	}
	if (xwrite((unsigned)stub, 0u, mover_start, size) != (int)size ||
	    xwrite((unsigned)stub, LIST_AT, &plan, sizeof(plan)) !=
	    (int)sizeof(plan)) {
		return refuse("memory error");
	}
	for (n = 0u; n != KOS_PERSONALITY_PAGES; ++n) {
		rows[n].handle = (unsigned)stub;
		rows[n].page = 0u;
	}
#if UPDATE_FLASH
	console_puts("Writing. This takes about 20 seconds.\r\n");
	console_puts("DO NOT SWITCH OFF. KonaOS starts by itself.\r\n");
#else
	console_puts("Starting.\r\n");
#endif
	console_flush();
	level = personality(rows, KOS_PERSONALITY_PAGES, 0u);
	printf(NAME ": refused, error %d\r\n", -level);
	return 1;
}
