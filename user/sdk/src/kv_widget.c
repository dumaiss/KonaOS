/** The commands for the widgets of a window. */
#include "kv_internal.h"

/** Put bytes into this client's part of the page. It belongs to the program
 * between two commands. */
int kv_put(const void *from, uint16_t length)
{
	int rc;

	if (!kv.on) return -KOS_ENODEV;
	if (length > KV_BLOCK_BYTES) return KV_BAD;
	if (!length) return 0;
	rc = vopen(&kv.view);
	if (rc) return rc;
	memcpy((uint8_t *)kv.view.ptr + (KV_SLOT(kv.slot) + KV_TEXT), from, length);
	(void)vclose(&kv.view);
	return 0;
}

int kv_widgets(uint16_t window, const void *block, uint16_t length, uint8_t records)
{
	struct kv_packet packet;
	int rc = kv_put(block, length);

	if (rc) return rc;
	packet.data.w[1] = KV_TEXT;
	packet.data.w[2] = length;
	packet.data.w[3] = records;
	return kv_command(&packet, KV_SET_WIDGETS, 8, window);
}

int kv_update(uint16_t window, uint8_t id, uint8_t what, const struct kv_widget *value)
{
	struct kv_packet packet;

	packet.data.b[2] = id;
	packet.data.b[3] = what;
	packet.data.w[2] = value->state;
	packet.data.w[3] = value->count;
	packet.data.w[4] = value->pos;
	packet.data.w[5] = value->flags;
	return kv_command(&packet, KV_UPDATE, 11, window);
}

int kv_text(uint16_t window, uint8_t id, const char *text)
{
	struct kv_packet packet;
	uint16_t length = strlen(text);
	int rc = kv_put(text, length);

	if (rc) return rc;
	packet.data.w[1] = id;
	packet.data.w[2] = KV_TEXT;
	packet.data.w[3] = length;
	return kv_command(&packet, KV_SET_TEXT, 8, window);
}

int kv_line(uint16_t window, uint8_t id, uint8_t room, uint16_t column, uint16_t line,
	    const void *row)
{
	struct kv_packet packet;
	uint16_t length = ((uint16_t)*(const uint8_t *)row << 1) + 1u;
	int rc = kv_put(row, length);

	if (rc) return rc;
	packet.data.b[2] = id;
	packet.data.b[3] = room;
	packet.data.w[2] = column;
	packet.data.w[3] = line;
	packet.data.w[4] = length;
	packet.data.b[10] = kv.keys;
	return kv_command(&packet, KV_EDIT_LINE, 11, window);
}

int kv_rows(uint16_t window, uint8_t id, uint16_t first, uint8_t rows,
	    const void *bytes, uint16_t length)
{
	struct kv_packet packet;
	int rc = kv_put(bytes, length);

	if (rc) return rc;
	packet.data.b[2] = id;
	packet.data.b[3] = rows;
	packet.data.w[2] = first;
	packet.data.w[3] = KV_TEXT;
	packet.data.w[4] = length;
	return kv_command(&packet, KV_ROWS_COMMAND, 10, window);
}
