/** The four window commands. */
#include "kv_internal.h"

uint16_t kv_value;

/** Fill in the common part. Return the desktop's status. */
int kv_command(struct kv_packet *packet, uint8_t op, uint8_t length, uint16_t id)
{
	int rc;

	packet->op = op;
	packet->length = length;
	packet->data.w[0] = id;
	rc = kv_call(packet);
	if (rc) return rc;
	if (packet->op != KV_RESULT) return -KOS_EIO;
	kv_value = packet->data.w[2];
	return packet->data.b[3];
}

int kv_create_flags(uint16_t id, uint16_t x, uint16_t y, uint16_t width, uint16_t height,
		    uint8_t flags)
{
	struct kv_packet packet;

	packet.data.w[1] = x;
	packet.data.w[2] = y;
	packet.data.w[3] = width;
	packet.data.w[4] = height;
	packet.data.w[5] = flags;
	return kv_command(&packet, KV_CREATE_WINDOW, 12, id);
}

int kv_create(uint16_t id, uint16_t x, uint16_t y, uint16_t width, uint16_t height)
{
	return kv_create_flags(id, x, y, width, height, KV_MAXIMIZED | KV_SIZABLE);
}

/** The desktop copies the text before it replies, so one place is enough. */
int kv_title(uint16_t id, const char *title)
{
	struct kv_packet packet;
	uint16_t length = strlen(title);
	uint8_t *text;
	int rc;

	if (!kv.on) return -KOS_ENODEV;
	if (length > KV_TITLE_MAX) return KV_BAD;
	memset(&packet, 0, sizeof packet);
	if (length) {
		packet.data.w[1] = KV_TEXT;
		rc = vopen(&kv.view);
		if (rc) return rc;
		text = (uint8_t *)kv.view.ptr + (KV_SLOT(kv.slot) + KV_TEXT);
		*text = (uint8_t)length;
		memcpy(text + 1, title, length);
		(void)vclose(&kv.view);
	}
	return kv_command(&packet, KV_SET_TITLE, 4, id);
}

int kv_show(uint16_t id)
{
	struct kv_packet packet;

	memset(&packet, 0, sizeof packet);
	return kv_command(&packet, KV_SHOW, 2, id);
}

int kv_busy(uint16_t id, uint8_t on)
{
	struct kv_packet packet;

	packet.data.b[2] = on;
	return kv_command(&packet, KV_BUSY, 3, id);
}

int kv_close(uint16_t id)
{
	struct kv_packet packet;

	memset(&packet, 0, sizeof packet);
	return kv_command(&packet, KV_CLOSE, 2, id);
}
