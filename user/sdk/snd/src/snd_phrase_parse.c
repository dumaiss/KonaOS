/* Foreground parser: no playback state or compiler dependency. */
#include "kos.h"
#include "kos/snd.h"

static uint8_t space(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
		c == '\v' || c == '\f';
}

static int token(const char *text, uint16_t *position, uint16_t duration,
		 snd_phrase_event_t *event)
{
	uint16_t p = *position;
	uint16_t value;
	int pitch;
	char c = text[p++];

	event->kind = SND_PHRASE_NOTE;
	event->note = 0u;
	event->ticks = duration;
	if (c == '~') {
		event->kind = SND_PHRASE_REST;
	} else {
		switch (c) {
		case 'c': pitch = 0; break;
		case 'd': pitch = 2; break;
		case 'e': pitch = 4; break;
		case 'f': pitch = 5; break;
		case 'g': pitch = 7; break;
		case 'a': pitch = 9; break;
		case 'b': pitch = 11; break;
		default: return -KOS_EINVAL;
		}
		if (text[p] == '#') { ++pitch; ++p; }
		else if (text[p] == 'b') { --pitch; ++p; }
		c = text[p++];
		if (c < '0' || c > '7') return -KOS_EINVAL;
		pitch += (c - '0') * 12 - 9;
		if (pitch < 0) return -KOS_EINVAL;
		event->note = (snd_note_t)pitch;
	}
	if (text[p] == '@') {
		++p;
		value = 0u;
		if (text[p] < '0' || text[p] > '9') return -KOS_EINVAL;
		while (text[p] >= '0' && text[p] <= '9') {
			uint8_t digit = (uint8_t)(text[p++] - '0');
			if (value > 6553u || (value == 6553u && digit > 5u))
				return -KOS_EINVAL;
			value = value * 10u + digit;
		}
		if (value == 0u) return -KOS_EINVAL;
		event->ticks = value;
	}
	if (text[p] != 0 && !space(text[p])) return -KOS_EINVAL;
	*position = p;
	return 0;
}

int snd_phrase_parse(const char *text, uint16_t default_ticks,
		     snd_phrase_event_t *events, uint16_t capacity,
		     uint16_t *written, uint16_t *error_offset)
{
	uint16_t p = 0u, count, start;
	uint8_t pass;
	snd_phrase_event_t event;

	if (written != (uint16_t *)0) *written = 0u;
	if (error_offset != (uint16_t *)0) *error_offset = 0u;
	if (written == (uint16_t *)0 || error_offset == (uint16_t *)0 ||
	    text == (const char *)0 || default_ticks == 0u ||
	    capacity > 16383u || (capacity != 0u && events == (snd_phrase_event_t *)0))
		return -KOS_EINVAL;
	while (text[p] != 0) {
		if (p == 65534u) return -KOS_EINVAL;
		++p;
	}
	/* First pass never publishes partial events, even for late grammar errors. */
	for (pass = 0u; pass != 2u; ++pass) {
		p = count = 0u;
		while (text[p] != 0) {
			if (space(text[p])) { ++p; continue; }
			start = p;
			if (text[p] == '|') {
				++p;
				if (text[p] == 0 || space(text[p])) continue;
				*error_offset = start;
				return -KOS_EINVAL;
			}
			if (token(text, &p, default_ticks, &event) < 0 || count == capacity) {
				*error_offset = start;
				return -KOS_EINVAL;
			}
			if (pass != 0u) events[count] = event;
			++count;
		}
	}
	*written = count;
	*error_offset = SND_PHRASE_NO_ERROR;
	return 0;
}
