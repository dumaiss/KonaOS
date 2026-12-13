/* Small valid memory source, no FILE or KRES ownership. */
#include "kos.h"
#include "kos/snd.h"
#include "kos/reader.h"
static const uint8_t song[] = {90,84,82,49,1,64,0,16,60,0,2,1,4,0,1,0,1,0,0,0,184,1,231,135,153,158,54,0,65,0,78,0,84,0,92,0,108,0,108,0,108,0,116,0,120,0,56,1,28,0,16,16,8,96,24,0,0,0,0,0,0,0,0,0,0,109,101,109,111,114,121,45,112,114,111,111,102,0,116,101,115,116,115,0,83,78,55,54,52,56,57,0,0,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,116,0,4,0,1,0,1,16,6,1,255,3,255,3,255,3,255,3,255,3,255,3,255,3,255,3,255,3,249,3,192,3,138,3,87,3,39,3,250,2,207,2,167,2,129,2,93,2,59,2,27,2,252,1,224,1,197,1,172,1,148,1,125,1,104,1,83,1,64,1,46,1,29,1,13,1,254,0,240,0,226,0,214,0,202,0,190,0,180,0,170,0,160,0,151,0,143,0,135,0,127,0,120,0,113,0,107,0,101,0,95,0,90,0,85,0,80,0,76,0,71,0,67,0,64,0,60,0,57,0,53,0,50,0,48,0,45,0,42,0,40,0,38,0,36,0,34,0,32,0,30,0,28,0,27,0,25,0,24,0,22,0,21,0,20,0,19,0,18,0,17,0,16,0,15,0,14,0,13,0,13,0,12,0,11,0,11,0,10,0,9,0,9,0,8,0,8,0,7,0,7,0};
int main(void)
{
	kos_reader_t reader;
	kos_memory_source_t source;
	int result;
	source.data = song; source.size = sizeof(song);
	result = kos_reader_from_memory(&reader, &source);
	if (result == 0) result = snd_open();
	if (result == 0) result = snd_ztr_open(&reader);
	if (result == 0) result = snd_ztr_prepare();
	while (result == SND_NEED_MORE) result = snd_ztr_prepare();
	if (result == 0) result = snd_ztr_play();
	if (result == 0) (void)snd_tick_ztr(16u);
	snd_ztr_close(); snd_close();
	printf("ztrmem: %s\r\n", result == 0 ? "PASS" : "FAIL");
	return result != 0;
}
