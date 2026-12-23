/*
 * video_render.c - renderer replica of VERA (second compile of video.c)
 *
 * Replays the VERA bus journal recorded by the machine core and renders its
 * share of the scanlines. Every global of video.c is renamed r_* (vera_rename.h)
 * so this copy is completely independent of the machine core's VERA.
 *
 * Replica-local stand-ins for the things the VERA model calls into (PSG, PCM,
 * SPI/SD card, audio) are defined at the bottom: audio and SD stay on the
 * machine core, a replica only needs the pixels.
 */
#define VERA_ROLE_RENDER 1

#include "vera_rename.h"

/* replica configuration: render lines [band k mod count == index] */
#include "video_render.h"
static unsigned r_vr_index = 0, r_vr_count = 1, r_vr_band = 4;
static inline _Bool vr_line_is_mine(unsigned y)
{
	return vr_band_is_mine(y / r_vr_band, r_vr_index, r_vr_count);
}

/* replica-local copies of globals video.c reads */
_Bool r_warp_mode;
float r_MHZ_unused;
unsigned char r_MHZ = 8;
_Bool r_log_video;
_Bool r_enable_midline;
unsigned short r_opcode_addr;

#include "video.c"

void vr_configure(unsigned index, unsigned count, unsigned band)
{
	r_vr_index = index;
	r_vr_count = count ? count : 1;
	r_vr_band = band ? band : 4;
}
void vr_set_mhz(unsigned char m) { r_MHZ = m; }
void vr_set_warp(_Bool w) { r_warp_mode = w; r_video_touch(); }
void vr_set_midline(_Bool on) { r_enable_midline = on; }
unsigned vr_band(void) { return r_vr_band; }
unsigned vr_count(void) { return r_vr_count; }
unsigned vr_index(void) { return r_vr_index; }

/* ---- stand-ins -------------------------------------------------------- */
/* the sound: only the replica that has been given the functions makes it */
#include "sound_model.h"
static _Bool vr_sound;
void    vr_set_sound(_Bool on) { vr_sound = on; }
void    r_pcm_reset(void) { if (vr_sound) snd_pcm_reset(); }
void    r_pcm_write_ctrl(uint8_t v) { if (vr_sound) snd_pcm_write_ctrl(v); }
uint8_t r_pcm_read_ctrl(void) { return 0; }
void    r_pcm_write_rate(uint8_t v) { if (vr_sound) snd_pcm_write_rate(v); }
uint8_t r_pcm_read_rate(void) { return 0; }
void    r_pcm_write_fifo(uint8_t v) { if (vr_sound) snd_pcm_write_fifo(v); }
bool    r_pcm_is_fifo_almost_empty(void) { return false; }
void    r_psg_reset(void) { if (vr_sound) snd_psg_reset(); }
void    r_psg_writereg(uint8_t r, uint8_t v) { if (vr_sound) snd_psg_writereg(r, v); }
uint8_t r_vera_spi_read(uint8_t a) { (void)a; return 0; }
void    r_vera_spi_write(uint8_t a, uint8_t v) { (void)a; (void)v; }
void    r_audio_render(void) { if (vr_sound) snd_render(); }

/* function table so the renderer loop can drive either copy of the replica */
#include "video_render.h"
const vr_api_t vr_api = {
	vr_configure, vr_set_mhz, vr_set_warp, r_video_init_headless, r_video_reset,
	r_video_write, r_video_read, r_video_step, r_video_framebuffer,
	r_video_frame_was_rendered, vr_set_midline, r_video_drop_next, vr_set_sound,
};
