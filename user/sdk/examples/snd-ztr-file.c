/* A stdio reader stays open and foreground service supplies resident orders. */
#include "snd-example.h"
#include "kos/reader.h"
int main(int argc, char **argv)
{
	FILE *file;
	kos_reader_t reader;
	struct snd_ztr_status status;
	int result;
	if (argc != 1) { console_puts("usage: snd-ztr-file FILE.ZTR\r\n"); return 1; }
	file = fopen(argv[0], "rb");
	if (file == (FILE *)0) return 1;
	result = kos_reader_from_stdio(&reader, file);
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
	snd_ztr_close(); snd_close(); (void)fclose(file);
	printf("snd-ztr-file: %s\r\n", result == 0 ? "PASS" : "FAIL");
	return result != 0;
}
