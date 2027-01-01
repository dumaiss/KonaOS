/* Memory commands D/M access the monitor's current map through diagnostic
 * syscalls. Reads accept 0000h-DFFFh; writes accept 0100h-DFFFh. The monitor
 * rejects malformed arguments and ranges before submitting the request.
 */

#include "monitor.h"
#include "kos.h"
#include "diag.h" /* the SDK diag wrappers */
#include "hexfmt.h"
#include "hexdump.h"
#include "status.h"

/* Reads allow 0000h-DFFFh; one past the window is the range limit. */
#define MON_MEM_READ_LIMIT 0xE000u

static void mon_mem_error(int result)
{
	if (result < 0) {
		zrt_status_err_code(result);
	}
}

/* Dump `len` bytes at `addr`, 16 bytes per row. */
static void mon_dump(unsigned int addr,
		     unsigned int len)
{
	unsigned char row[16];
	char text[ZRT_HEXDUMP_ROW_MAX];

	while (len != 0) {
		unsigned int count = (len > 16u) ? 16u : len;
		unsigned int i;

		for (i = 0; i < count; ++i) {
			struct kos_diag_mem_read_args req;
			int value;


			req.address = (unsigned int)(addr + i);
			value = diag_mem_read(&req);
			if (value < 0) {
				mon_mem_error(value);
				return;
			}
			row[i] = (unsigned char)value;
		}
		zrt_hexdump_row(text, addr, row, count);
		console_puts(text);
		console_puts("\r\n");
		addr = (unsigned int)(addr + count);
		len -= count;
	}
}

void mon_cmd_mem(char *cursor, unsigned char modify)
{

	unsigned int addr;
	unsigned int length;
	unsigned int value;

	if (!zrt_parse_hex(&cursor, &addr)) {
		zrt_status_err_arg();
		return;
	}
	if (modify) {
		struct kos_diag_mem_write_args req;
		int result;

		if (!zrt_parse_hex8(&cursor, &value) ||
		    !zrt_line_end(&cursor)) {
			zrt_status_err_arg();
			return;
		}
		if (addr < KOS_DIAG_MEM_WRITE_MIN ||
		    addr > KOS_DIAG_MEM_WRITE_MAX) {
			zrt_status_err_arg();
			return;
		}

		req.value = (unsigned char)value;
		req.address = addr;
		result = diag_mem_write(&req);
		if (result < 0) {
			mon_mem_error(result);
			return;
		}
		zrt_status_ok();
		return;
	}

	if (!zrt_parse_hex(&cursor, &length) || !zrt_line_end(&cursor)) {
		zrt_status_err_arg();
		return;
	}
	if (addr >= MON_MEM_READ_LIMIT ||
	    length > (unsigned int)(MON_MEM_READ_LIMIT - addr)) {
		zrt_status_err_arg();
		return;
	}
	mon_dump(addr, length);
}
