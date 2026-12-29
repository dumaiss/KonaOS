/** Menus, and reading a field. */
#include "kv_internal.h"

int kv_menu(uint16_t window, const void *block, uint16_t length)
{
	struct kv_packet packet;
	int rc = kv_put(block, length);

	if (rc) return rc;
	packet.data.w[1] = KV_TEXT;
	packet.data.w[2] = length;
	return kv_command(&packet, KV_SET_MENU, 6, window);
}

int kv_item(uint16_t window, uint16_t command, uint8_t flags)
{
	struct kv_packet packet;

	packet.data.w[1] = command;
	packet.data.b[4] = flags;
	return kv_command(&packet, KV_SET_ITEM, 5, window);
}

/** The desktop writes the text before it replies, and nothing else after. */
int kv_get_text(uint16_t window, uint8_t id, char *text, uint16_t room)
{
	struct kv_packet packet;
	int rc;

	if (!room) return KV_NO_ROOM;
	packet.data.w[1] = id;
	packet.data.w[2] = KV_TEXT;
	packet.data.w[3] = room - 1u > KV_BLOCK_BYTES ? KV_BLOCK_BYTES : room - 1u;
	rc = kv_command(&packet, KV_GET_TEXT, 8, window);
	if (rc) return rc;
	rc = vopen(&kv.view);
	if (rc) return rc;
	memcpy(text, (uint8_t *)kv.view.ptr + (KV_SLOT(kv.slot) + KV_TEXT), kv_value);
	(void)vclose(&kv.view);
	text[kv_value] = 0;
	return KV_OK;
}
