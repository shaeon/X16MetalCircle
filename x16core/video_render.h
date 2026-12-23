/* video_render.h - API of the renderer replica (video_render.c) */
#ifndef X16METAL_VIDEO_RENDER_H
#define X16METAL_VIDEO_RENDER_H
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Which bands of lines each renderer draws. With two, the second one also makes the sound: it gets
 * three of every eight. */
static inline bool vr_band_is_mine(unsigned band, unsigned index, unsigned count)
{
	return count == 2 ? (((0x92u >> (band & 7)) & 1) == index) : band % count == index;
}
void vr_configure(unsigned index, unsigned count, unsigned band);
void vr_set_mhz(unsigned char m);
void vr_set_warp(bool w);
unsigned vr_band(void);
unsigned vr_count(void);
unsigned vr_index(void);

/* replica VERA entry points (renamed copies of video.c's) */
void     r_video_reset(void);
void     r_video_write(uint8_t reg, uint8_t value);
uint8_t  r_video_read(uint8_t reg, bool debugOn);
bool     r_video_step(float mhz, float steps, bool midline);
void     r_video_init_headless(void);
const uint16_t *r_video_framebuffer(void);
bool     r_video_frame_was_rendered(void);
void     r_video_drop_next(void);
void     vr_set_sound(bool on);
extern bool r_warp_mode;
extern uint8_t r_MHZ;
/* The replica is built twice (the second object has every global symbol renamed
 * with the c1_ prefix, see tools/dup_replica.sh) so each renderer core owns a
 * completely private VERA. Call it through this table. */
typedef struct {
	void     (*configure)(unsigned index, unsigned count, unsigned band);
	void     (*set_mhz)(unsigned char m);
	void     (*set_warp)(bool w);
	void     (*init_headless)(void);
	void     (*reset)(void);
	void     (*write)(uint8_t reg, uint8_t value);
	uint8_t  (*read)(uint8_t reg, bool debug);
	bool     (*step)(float mhz, float steps, bool midline);
	const uint16_t *(*framebuffer)(void);   /* 640x480 RGB565 */
	bool     (*frame_was_rendered)(void);
	void     (*set_midline)(bool on);       /* raster effects in the middle of a line */
	void     (*drop_next)(void);            /* the next frame is followed, but not drawn */
	void     (*set_sound)(bool on);         /* this replica also makes the sound (sound_model.h) */
} vr_api_t;
extern const vr_api_t vr_api;     /* replica A (renderer 0) */
extern const vr_api_t c1_vr_api;  /* replica B (renderer 1) */

#ifdef __cplusplus
}
#endif
#endif
