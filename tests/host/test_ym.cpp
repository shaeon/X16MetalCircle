// Host test: the YM2151 idle skip must not change what is heard.
// Plays note / silence / note and writes every sample to stdout as int16 pairs.
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
extern "C" {
void YM_Create(int); void YM_init(int, int);
void YM_stream_update(uint16_t *, uint32_t);
void YM_write_reg(uint8_t, uint8_t);
void snd_ym_write(uint8_t, uint8_t);
void ym_model_step(uint32_t);
void sound_journal_ym(uint8_t r, uint8_t v) { snd_ym_write(r, v); }      /* (in the emulator, through the journal) */
}
static std::vector<int16_t> out;
static void run(uint32_t n)
{
	std::vector<int16_t> b(n * 2);
	YM_stream_update((uint16_t *) b.data(), n);
	ym_model_step(n);
	out.insert(out.end(), b.begin(), b.end());
}
static void wr(uint8_t r, uint8_t v) { YM_write_reg(r, v); run(16); }   // 16 samples clear the busy flag
int main()
{
	YM_Create(3579545); YM_init(3579545 / 64, 60);
	wr(0x20, 0xC7);                       // both channels, algorithm 7
	wr(0x28, 0x4A); wr(0x30, 0);          // pitch
	for (int o = 0; o < 32; o += 8) {
		wr(0x40 + o, 0x01); wr(0x60 + o, 0x00); wr(0x80 + o, 0x1F);
		wr(0xA0 + o, 0x00); wr(0xC0 + o, 0x00); wr(0xE0 + o, 0x0F);
	}
	wr(0x08, 0x78); run(20000);           // note on
	wr(0x08, 0x00); run(60000);           // note off, then long silence (idle skip kicks in)
	size_t second = out.size();
	wr(0x08, 0x78); run(20000);           // second note
	wr(0x08, 0x00); run(30000);
	FILE *f = fopen(getenv("YM_OUT"), "wb");
	fwrite(&second, sizeof second, 1, f);
	fwrite(out.data(), 2, out.size(), f);
	fclose(f);
	return 0;
}
