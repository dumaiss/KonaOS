/** Permanent playback callbacks for the timer and scripted storage tests. */
#ifndef PLAYBACK_H
#define PLAYBACK_H
#include "kos/reader.h"
struct playback_stall {
	kos_reader_t inner;
	unsigned int at;
	unsigned int left;
	unsigned int served;
};
extern volatile unsigned char playback_playing;
extern volatile unsigned int playback_events;
/** Deliver count only while active. No calls to overlay code are permitted. */
void playback_on_timer(unsigned int count, unsigned int missed);
/** Return no bytes for the requested stalls, then delegate the exact request. */
int playback_stall_read_at(void *context, uint32_t offset, void *dst,
			   uint16_t requested);
#endif
