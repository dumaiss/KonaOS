/* Simulator performance probe: ordinary SDK calls, controlled by the host. */
#include "kos.h"
#include "kos/sound.h"
#include "zones.h"

unsigned int perf_size, perf_items, perf_result;
unsigned int perf_address, perf_length;
unsigned int perf_object, perf_token, perf_far_address;
int perf_sound;
FILE *perf_stream;
static char perf_scratch[512];
/* Memory outside of the zone view belongs to the program only if it is
 * linked. The host checks that no page boundary crosses the buffer. */
static char perf_space[4098 + 511];
unsigned int perf_buffer;

void perf_ready(void) { __asm nop __endasm; }
void perf_open_read(void) { perf_stream = fopen("/fs/SMALL.BIN", "rb"); }
void perf_open_write(void) { perf_stream = fopen("/fs/WRITE.BIN", "wb"); }
/* Cache states a read starts from: a writable open drops the whole cache
 * ("cold"); a full read of SMALL.BIN then a block of OTHER.BIN leaves
 * every SMALL block cached with the ring on the other file ("warm"). */
void perf_prepare_cold(void)
{
	FILE *file = fopen("/fs/WRITE.BIN", "wb");

	if (file != (FILE *)0) {
		(void)fclose(file);
	}
}
void perf_prepare_warm(void)
{
	FILE *file = fopen("/fs/SMALL.BIN", "rb");

	while (fread(perf_scratch, 1u, 512u, file) == 512u) {
	}
	(void)fclose(file);
	file = fopen("/fs/OTHER.BIN", "rb");
	(void)fread(perf_scratch, 1u, 512u, file);
	(void)fclose(file);
}
void perf_close(void) { perf_result = fclose(perf_stream); }
void perf_read(void)
{
	perf_result = fread((void *)perf_address, perf_size, perf_items,
			    perf_stream);
}
void perf_write(void)
{
	perf_result = fwrite((const void *)perf_address, perf_size, perf_items,
			     perf_stream);
}
void perf_fputs(void)
{
	perf_result = (unsigned int)fputs((const char *)perf_address,
					  perf_stream);
}
void perf_console(void)
{
	perf_result = console_puts((const char *)perf_address);
}
void perf_flush(void) { perf_result = console_flush(); }
void perf_sound_write(void)
{
	perf_result = sound_write(perf_sound,
		(const struct ksound_write *)perf_address, perf_length);
}
/* Zephyr-80: two prepared views of a 16 KiB object in the data zone
 * `view` (8000h-BFFFh), its two halves' first page each. */
struct kview perf_view, perf_view2;
void perf_far_open(void) { perf_result = vopen(&perf_view); }
void perf_far_close(void) { perf_result = vclose(&perf_view); }
void perf_view_replace(void)
{
	perf_result = vreplace(&perf_view, &perf_view2);
}
void perf_view_back(void)
{
	perf_result = vreplace(&perf_view2, &perf_view);
}

int main(void)
{
	perf_buffer = ((unsigned int)perf_space + 511u) & 0xFE00u;
	perf_sound = sound_open(0u);
	perf_object = (unsigned int)xalloc(2u, KOS_XMEM_FLAG_UNITS);
	(void)xview(perf_object, 0ul, 0x4000u, ZONE_VIEW, &perf_view);
	(void)xview(perf_object, 0x2000ul, 0x2000u, ZONE_VIEW, &perf_view2);
	perf_far_address = (unsigned int)perf_view.ptr;
	perf_token = perf_view.id;
	perf_ready();
	for (;;) { __asm halt __endasm; }
}
