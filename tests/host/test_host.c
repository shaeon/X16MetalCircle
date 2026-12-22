/* test_host.c - host test driver for the portable X16 core.
 *   test_host run <renderers> <machine_frames> <crc_out_file>
 *   test_host cache
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <stdatomic.h>
#include "machine.h"
#include "platform.h"
#include "imgcache.h"
#include "rom_test.h"

extern unsigned host_num_renderers;
extern uint32_t host_frame_crc[];
extern atomic_uint host_frames_complete;
extern void machine_toggle_warp(void);

static volatile int io_stop;
static void *t_machine(void *a) { (void)a; machine_run(); return 0; }
static void *t_io(void *a) { (void)a; while (!io_stop) { if (!machine_service_io()) usleep(50); } return 0; }
struct ra { unsigned i, n; };
static void *t_render(void *a) { struct ra *r = a; if (getenv("X16_FULL")) render_core_run(0, 1); else render_core_run(r->i, r->n); return 0; }

static int make_image(const char *path, size_t bytes)
{
	FILE *f = fopen(path, "wb");
	if (!f) return 1;
	for (size_t i = 0; i < bytes; i += 512) {
		unsigned char sec[512];
		for (int k = 0; k < 512; k++) sec[k] = (unsigned char)((i / 512) * 7 + k);
		fwrite(sec, 1, 512, f);
	}
	fclose(f);
	return 0;
}

static int test_run(unsigned renderers, unsigned frames, const char *out)
{
	static uint8_t rom[512 * 1024];
	memcpy(rom, test_rom_bank0, sizeof test_rom_bank0);
	machine_config_t c = { rom, sizeof rom, 64, 8, renderers, true, 0 };
	host_num_renderers = renderers;
	machine_init(&c);
	if (getenv("X16_NOAUDIO")) { extern void audio_close(void); audio_close(); }
	if (make_image("/tmp/x16test.img", 8u << 20)) return 1;
	machine_request_disk("/tmp/x16test.img");

	pthread_t tm, ti, tr[2];
	struct ra ra[2] = { {0, renderers}, {1, renderers} };
	pthread_create(&ti, 0, t_io, 0);
	for (unsigned i = 0; i < renderers; i++) pthread_create(&tr[i], 0, t_render, &ra[i]);
	machine_toggle_warp();
	pthread_create(&tm, 0, t_machine, 0);

	uint64_t t0 = plat_micros();
	while (machine_frames() < frames && plat_micros() - t0 < 120000000ull) usleep(1000);
	uint64_t t1 = plat_micros();
	machine_request_quit();
	pthread_join(tm, 0);
	for (unsigned i = 0; i < renderers; i++) pthread_join(tr[i], 0);
	io_stop = 1;
	pthread_join(ti, 0);

	unsigned n = atomic_load(&host_frames_complete);
	printf("renderers=%u machine_frames=%llu rendered_frames=%u time=%.2fs disk_attached=%d cache=%u%%\n",
	       renderers, (unsigned long long)machine_frames(), n, (t1 - t0) / 1e6,
	       machine_disk_attached(), machine_disk_cache_percent());
	{ extern uint8_t host_pages[][1280*720*4]; char rn[300]; snprintf(rn, sizeof rn, "%s.raw", out); FILE *r = fopen(rn, "wb"); fwrite(host_pages[4], 1, 1280*720*4, r); fclose(r); }
	FILE *f = fopen(out, "w");
	for (unsigned i = 0; i < n && i < 4096; i++) fprintf(f, "%u %08x\n", i, host_frame_crc[i]);
	fclose(f);
	return 0;
}

static int test_cache(void)
{
	make_image("/tmp/x16cache.img", 3u << 20);
	plat_file *pf = plat_fopen("/tmp/x16cache.img", true);
	imgcache_t *c = imgcache_create(pf, 256u << 20);
	imgcache_set_inline_service(c, true);
	unsigned char buf[1024];
	int bad = 0;
	for (int s = 0; s < 6000; s += 37) {
		if (imgcache_read(c, (uint64_t)s * 512, buf, 1024) != 1024) { bad++; continue; }
		for (int k = 0; k < 1024; k++) {
			unsigned long sec = s + k / 512;
			if (buf[k] != (unsigned char)(sec * 7 + (k % 512))) { bad++; break; }
		}
	}
	unsigned char w[600]; memset(w, 0xA5, sizeof w);
	imgcache_write(c, 1000 * 512 + 100, w, sizeof w);
	imgcache_flush(c);
	unsigned char chk[600];
	plat_fread_at(pf, 1000 * 512 + 100, chk, sizeof chk);
	if (memcmp(chk, w, sizeof w)) bad++;
	printf("cache test: %s (loaded %u%%)\n", bad ? "FAIL" : "ok", imgcache_loaded_percent(c));
	imgcache_destroy(c);
	plat_fclose(pf);
	return bad != 0;
}

int main(int argc, char **argv)
{
	if (argc >= 5 && !strcmp(argv[1], "run")) return test_run(atoi(argv[2]), atoi(argv[3]), argv[4]);
	if (argc >= 2 && !strcmp(argv[1], "cache")) return test_cache();
	fprintf(stderr, "usage\n");
	return 2;
}
