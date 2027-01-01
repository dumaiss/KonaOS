/*
 * Settings in flash page 3Eh (abi/kos/setting.h, docs/settings.md).
 *
 * The page has two blocks of 4 KiB, the unit that the chip erases. One is in
 * use. It starts with 'K', 'S', a number and its complement, then entries
 * follow: name size, value size, name, value, two check bytes. A new value is
 * a new entry at the end, and the last one of a name counts. Without room,
 * the current values go to the other block with the next number, and its
 * header is written last.
 *
 * The first byte of an entry is written last as well. So whenever the power
 * fails, there is the old value or the new one.
 *
 * The page is read once, at the first request. After that a table tells where
 * the current value of each name is, since nobody else writes here.
 *
 * The service group runs from SRAM and no interrupt path reads flash, so the
 * chip may be busy while the system goes on. kos_driver_copy moves every
 * byte: it maps the page and brings the copy windows back.
 */

#include "kos/errno.h"
#include "kos/setting.h"
#include "kos/syscall.h"
#include "memory.h"
#include "process.h"
#include "kernel/memory/pages.h"
#include "kernel/syscall/diag.h"
#include "kernel/syscall/setting.h"

#define BLOCK      0x1000u
#define FIRST      4u		/* behind the block's header */
#define NONE       0xFFFFu
#define ENTRY_MAX  (2u + KOS_SETTING_NAME_MAX + KOS_SETTING_VALUE_MAX + 2u)

static const uint8_t setting_page[1] = {KOS_SETTING_PAGE};
/* The chip sees command addresses 5555h and 2AAAh in these pages. */
static const uint8_t command_page1[1] = {2u};
static const uint8_t command_page2[1] = {1u};

/* One request at a time: calls are not preempted. */
static uint8_t entry[ENTRY_MAX];	/* what load() read last */
static uint8_t fresh[ENTRY_MAX];	/* the new entry */
static char key[KOS_SETTING_NAME_MAX + 1u];
static uint8_t known;			/* the rest below is valid */
static uint16_t block;			/* the block in use, or NONE */
static uint16_t end;			/* behind its last good entry */
static uint8_t number;			/* of that block */
static uint8_t rows;			/* settings that have a value */
static uint16_t row_at[KOS_SETTING_COUNT_MAX];	/* their entries */
static uint8_t row_sum[KOS_SETTING_COUNT_MAX];	/* sums of their names */

static void flash_get(uint16_t offset, uint8_t *to, uint8_t length)
{
	kos_driver_copy(setting_page, offset, (const uint8_t *)0,
			(uint16_t)to, length);
}

static void flash_put(const uint8_t *page, uint16_t offset, uint8_t value)
{
	static uint8_t byte;

	byte = value;
	kos_driver_copy((const uint8_t *)0, (uint16_t)&byte, page, offset, 1u);
}

static void flash_command(uint8_t command)
{
	flash_put(command_page1, 0x1555u, 0xAAu);
	flash_put(command_page2, 0x0AAAu, 0x55u);
	flash_put(command_page1, 0x1555u, command);
}

/** Wait until the byte reads as value; a busy chip shows bit 7 inverted. */
static uint8_t flash_failed(uint16_t offset, uint8_t value)
{
	static uint8_t seen;
	uint16_t tries = 2000u;

	do {
		flash_get(offset, &seen, 1u);
		if (seen == value) {
			return 0u;
		}
	} while (--tries != 0u);
	return 1u;
}

static uint8_t program_failed(uint16_t offset, uint8_t value)
{
	if (value == 0xFFu) {
		return 0u;
	}
	flash_command(0xA0u);
	flash_put(setting_page, offset, value);
	return flash_failed(offset, value);
}

static uint8_t erase_failed(uint16_t at)
{
	flash_command(0x80u);
	flash_put(command_page1, 0x1555u, 0xAAu);
	flash_put(command_page2, 0x0AAAu, 0x55u);
	flash_put(setting_page, at, 0x30u);
	return flash_failed(at, 0xFFu);
}

static uint8_t entry_size(const uint8_t *e)
{
	return (uint8_t)(e[0] + e[1] + 4u);
}

/** Two running sums over all but the check bytes, stored behind them or
 * compared with what is there. */
static uint8_t check(uint8_t *e, uint8_t store)
{
	uint8_t left = (uint8_t)(entry_size(e) - 2u);
	uint8_t a = 0x5Au, b = 0u;

	do {
		a = (uint8_t)(a + *e++);
		b = (uint8_t)(b + a);
	} while (--left != 0u);
	if (store != 0u) {
		e[0] = a;
		e[1] = b;
	}
	return e[0] == a && e[1] == b;
}

/** Read the entry at offset to entry. Return its size, or 0 for the end,
 * which is also the first entry that is not complete. */
static uint8_t load(uint16_t offset)
{
	uint16_t room = (uint16_t)(block + BLOCK - offset);

	if (room < 6u) {
		return 0u;
	}
	flash_get(offset, entry, 2u);
	if (entry[0] == 0u || entry[0] > KOS_SETTING_NAME_MAX ||
	    entry[1] > KOS_SETTING_VALUE_MAX || entry_size(entry) > room) {
		return 0u;
	}
	flash_get(offset, entry, entry_size(entry));
	return check(entry, 0u) ? entry_size(entry) : 0u;
}

/** Choose the block in use: the one with the later number. */
static void find_block(void)
{
	uint16_t at = 0u;

	block = NONE;
	number = 0u;
	do {
		flash_get(at, entry, FIRST);
		if (entry[0] == 'K' && entry[1] == 'S' &&
		    (uint8_t)(entry[2] ^ entry[3]) == 0xFFu &&
		    (block == NONE || (uint8_t)(entry[2] - number) < 0x80u)) {
			block = at;
			number = entry[2];
		}
		at += BLOCK;
	} while (at != 2u * BLOCK);
}

static uint8_t same_name(const uint8_t *e, const char *name)
{
	uint8_t n = e[0];
	const uint8_t *in = e + 2;

	do {
		if (*in++ != (uint8_t)*name++) {
			return 0u;
		}
	} while (--n != 0u);
	return *name == '\0';
}

/** Find key in the table. Its entry is in entry afterwards. Return the row,
 * or rows if it has no value. */
static uint8_t find_key(void)
{
	const char *c = key;
	uint8_t sum = 0u, i;

	do {
		sum = (uint8_t)((uint8_t)(sum << 1) + (uint8_t)*c);
	} while (*c++ != '\0');
	for (i = 0u; i != rows; ++i) {
		if (row_sum[i] == sum) {
			(void)load(row_at[i]);
			if (same_name(entry, key)) {
				return i;
			}
		}
	}
	/* For keep(): the row after the last is where a new name would go. */
	if (i != KOS_SETTING_COUNT_MAX) {
		row_sum[i] = sum;
	}
	return i;
}

static void key_from_entry(void)
{
	uint8_t i;

	for (i = 0u; i != entry[0]; ++i) {
		key[i] = (char)entry[2u + i];
	}
	key[i] = '\0';
}

/** The entry at offset is now the last one of key, whose row is given. */
static void keep(uint8_t row, uint16_t offset, uint8_t value)
{
	if (value == 0u) {
		if (row != rows) {
			--rows;
			row_at[row] = row_at[rows];
			row_sum[row] = row_sum[rows];
		}
	} else if (row != KOS_SETTING_COUNT_MAX) {
		row_at[row] = offset;
		if (row == rows) {
			++rows;
		}
	}
}

/** Read the page and build the table. */
static void learn(void)
{
	uint8_t size, value, row;

	find_block();
	rows = 0u;
	known = 1u;
	if (block == NONE) {
		return;
	}
	end = block + FIRST;
	while ((size = load(end)) != 0u) {
		value = entry[1];
		key_from_entry();
		row = find_key();
		keep(row, end, value);
		end += size;
	}
}

/** Write e, its first byte last. */
static uint8_t write_failed(uint16_t offset, const uint8_t *e)
{
	uint8_t i = entry_size(e);

	while (i-- != 0u) {
		if (program_failed(offset + i, e[i])) {
			return 1u;
		}
	}
	return 0u;
}

/** Is there room for the new entry, and nothing left of a broken one? */
static uint8_t tail_free(void)
{
	uint8_t size = entry_size(fresh);
	uint8_t i;

	if (block == NONE || size > (uint16_t)(block + BLOCK - end)) {
		return 0u;
	}
	flash_get(end, entry, size);
	for (i = 0u; i != size; ++i) {
		if (entry[i] != 0xFFu) {
			return 0u;
		}
	}
	return 1u;
}

/** Write the current values and the new one, whose old row is given, to the
 * other block. */
static int move_block(uint8_t row)
{
	uint16_t to = block == 0u ? BLOCK : 0u;
	uint16_t out = FIRST + entry_size(fresh);
	uint8_t i, size;

	/* Nothing is erased if it cannot fit. */
	for (i = 0u; i != rows; ++i) {
		if (i != row) {
			out += load(row_at[i]);
		}
	}
	if (out > BLOCK) {
		return -KOS_ENOSPC;
	}
	if (erase_failed(to)) {
		return -KOS_EIO;
	}
	out = to + FIRST;
	for (i = 0u; i != rows; ++i) {
		if (i != row) {
			size = load(row_at[i]);
			if (write_failed(out, entry)) {
				return -KOS_EIO;
			}
			out += size;
		}
	}
	++number;
	if ((fresh[1] != 0u && write_failed(out, fresh)) ||
	    program_failed(to + 3u, (uint8_t)~number) ||
	    program_failed(to + 2u, number) ||
	    program_failed(to + 1u, 'S') || program_failed(to, 'K')) {
		return -KOS_EIO;
	}
	known = 0u;			/* read the new block */
	return 0;
}

static int set_value(uint8_t length)
{
	uint8_t row = find_key();
	uint8_t i, n = 0u;
	int result;

	/* fresh already holds the value, behind the largest name. */
	while (key[n] != '\0') {
		fresh[2u + n] = (uint8_t)key[n];
		++n;
	}
	for (i = 0u; i != length; ++i) {
		fresh[2u + n + i] = fresh[2u + KOS_SETTING_NAME_MAX + i];
	}
	fresh[0] = n;
	fresh[1] = length;
	(void)check(fresh, 1u);
	if (row == rows) {
		if (length == 0u) {
			return -KOS_ENOENT;
		}
		if (rows == KOS_SETTING_COUNT_MAX) {
			return -KOS_ENOSPC;
		}
	} else {
		/* The same value again costs no flash. */
		n = entry_size(fresh);
		if (n == entry_size(entry)) {
			while (n != 0u && entry[n - 1u] == fresh[n - 1u]) {
				--n;
			}
			if (n == 0u) {
				return 0;
			}
		}
	}
	if (tail_free()) {
		if (!write_failed(end, fresh)) {
			keep(row, end, length);
			end += entry_size(fresh);
			return 0;
		}
		result = -KOS_EIO;
	} else {
		result = move_block(row);
	}
	if (result == -KOS_EIO) {
		known = 0u;		/* look what is there now */
	}
	return result;
}

/** SYS_SETTING. Return the result in HL, or a negative errno. */
int kos_setting(uint16_t address)
{
	const struct kos_setting_args *args =
		(const struct kos_setting_args *)address;
	const uint8_t *map = kos_caller_map();
	uint16_t name, value;
	uint8_t operation, length, i;

	if (!kos_syscall_block_ok(address, sizeof(*args))) {
		return -KOS_EINVAL;
	}
	operation = args->operation;
	length = args->length;
	name = args->name;
	value = args->value;
	if (!kos_syscall_buffer_ok(name, sizeof(key))) {
		return -KOS_EINVAL;
	}
	if (known == 0u) {
		learn();
	}
	if (operation == KOS_SETTING_NAME) {
		if (length >= rows) {
			return -KOS_ENOENT;
		}
		(void)load(row_at[length]);
		key_from_entry();
		kos_driver_copy((const uint8_t *)0, (uint16_t)key, map, name,
				sizeof(key));
		return 0;
	}
	kos_driver_copy(map, name, (const uint8_t *)0, (uint16_t)key,
			sizeof(key));
	for (i = 0u; key[i] != '\0'; ) {
		if (++i == sizeof(key)) {
			return -KOS_EINVAL;
		}
	}
	if (i == 0u || (length != 0u && !kos_syscall_buffer_ok(value, length))) {
		return -KOS_EINVAL;
	}
	if (operation == KOS_SETTING_GET) {
		if (find_key() == rows) {
			return -KOS_ENOENT;
		}
		if (length > entry[1]) {
			length = entry[1];
		}
		kos_driver_copy((const uint8_t *)0, (uint16_t)entry + 2u + entry[0],
				map, value, length);
		return entry[1];
	}
	if (operation != KOS_SETTING_SET || length > KOS_SETTING_VALUE_MAX) {
		return -KOS_EINVAL;
	}
	kos_driver_copy(map, value, (const uint8_t *)0,
			(uint16_t)fresh + 2u + KOS_SETTING_NAME_MAX, length);
	return set_value(length);
}

/** Boot policy: does the setting "root" name the shell? */
uint8_t kos_setting_root_shell(void)
{
	static const char name[] = "root";
	static const char shell[] = "shell";
	uint8_t i;

	learn();
	for (i = 0u; i != sizeof(name); ++i) {
		key[i] = name[i];
	}
	if (find_key() == rows || entry[1] != sizeof(shell) - 1u) {
		return 0u;
	}
	for (i = 0u; i != sizeof(shell) - 1u; ++i) {
		if (entry[2u + sizeof(name) - 1u + i] != (uint8_t)shell[i]) {
			return 0u;
		}
	}
	return 1u;
}
