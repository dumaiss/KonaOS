/* A pre-rendered stream can target any one of the four chips. */
#include "snd-example.h"
#include "kos/reader.h"
int main(int argc, char **argv)
{
	FILE *file;
	kos_reader_t reader;
	struct snd_zvg_status status;
	uint8_t chip;
	int result;
	if (argc != 2 || argv[1][1] != 0 || argv[1][0] < '0' || argv[1][0] > '3') {
		console_puts("usage: snd-zvg FILE.ZVG CHIP(0..3)\r\n"); return 1;
	}
	chip = (uint8_t)(argv[1][0] - '0');
	file = fopen(argv[0], "rb");
	if (file == (FILE *)0) return 1;
	result = kos_reader_from_stdio(&reader, file);
	if (result == 0) result = snd_open();
	if (result == 0) result = snd_zvg_open(&reader, chip);
	if (result == 0) result = snd_zvg_prepare();
	if (result == 0) result = snd_zvg_play();
	if (result == 0) result = snd_example_begin();
	if (result == 0) {
		snd_example_wait(120u);
		(void)snd_zvg_get_status(&status);
		if (status.underruns != 0u || status.last_error < 0) result = -KOS_EIO;
		snd_example_end();
	}
	snd_zvg_close(); snd_close(); (void)fclose(file);
	printf("snd-zvg: %s\r\n", result == 0 ? "PASS" : "FAIL");
	return result != 0;
}
