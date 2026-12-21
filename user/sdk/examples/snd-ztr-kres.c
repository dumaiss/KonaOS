/* A resource and its container remain borrowed until the ZTR source is closed. */
#include "snd-example.h"
#include "kos/reader.h"
#include "kos/kres.h"
#include "kos/kres_konaos.h"
static uint8_t context;
static kres_container container;
static kres_resource resource;
int main(int argc, char **argv)
{
	kos_reader_t reader;
	struct snd_ztr_status status;
	int result;
	if (argc != 2) { console_puts("usage: snd-ztr-kres FILE.KPR RESOURCE\r\n"); return 1; }
	kres_install(&kres_io_konaos_read, &context);
	result = kres_open(&container, argv[0], KRES_OPEN_READ);
	if (result == 0) result = kres_get(&container, argv[1], &resource, KRES_OPEN_READ);
	if (result == 0) result = kos_reader_from_kres(&reader, &resource);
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
	snd_ztr_close(); snd_close();
	(void)kres_rclose(&resource); (void)kres_close(&container);
	console_puts(result == 0 ? "snd-ztr-kres: PASS\r\n" :
		     "snd-ztr-kres: FAIL\r\n");
	return result != 0;
}
