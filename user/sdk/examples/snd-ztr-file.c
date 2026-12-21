/* A file handle stays open and foreground service supplies resident orders. */
#include "snd-example.h"
#include "kos/reader.h"
#include "kos/protocol.h"
int main(int argc, char **argv)
{
	kos_handle_source_t source;
	kos_reader_t reader;
	struct snd_ztr_status status;
	int result;
	if (argc != 1) { console_puts("usage: snd-ztr-file FILE.ZTR\r\n"); return 1; }
	result = open(argv[0], KFS_O_READ);
	if (result < 0) return 1;
	source.handle = (unsigned int)result;
	result = kos_reader_from_handle(&reader, &source);
	if (result == 0) result = snd_open();
	if (result == 0) result = snd_ztr_open(&reader);
	if (result == 0) result = snd_ztr_prepare();
	while (result == SND_NEED_MORE) result = snd_ztr_prepare();
	if (result == 0) result = snd_ztr_play();
	if (result == 0) result = snd_example_begin();
	if (result == 0) {
		snd_example_wait(120u);
		(void)snd_ztr_get_status(&status);
		if (status.underruns != 0u || status.last_error < 0) result = -KOS_EIO;
		snd_example_end();
	}
	snd_ztr_close(); snd_close(); (void)close(source.handle);
	console_puts(result == 0 ? "snd-ztr-file: PASS\r\n" :
		     "snd-ztr-file: FAIL\r\n");
	return result != 0;
}
