/* vera_rename.h - GENERATED (see tools/gen_rename.sh). Gives the renderer replica of video.c
 * private symbols so that both copies link into one binary. */
#ifndef X16METAL_VERA_RENAME_H
#define X16METAL_VERA_RENAME_H
#define frame_count r_frame_count
#define kernal_mouse_enabled r_kernal_mouse_enabled
#define layer_properties r_layer_properties
#define mouse_grabbed r_mouse_grabbed
#define no_keyboard_capture r_no_keyboard_capture
#define ntsc_half_cnt r_ntsc_half_cnt
#define ntsc_scan_pos_y r_ntsc_scan_pos_y
#define prev_layer_properties r_prev_layer_properties
#define sprite_properties r_sprite_properties
#define vga_scan_pos_x r_vga_scan_pos_x
#define vga_scan_pos_y r_vga_scan_pos_y
#define video_palette r_video_palette
#define fx_affine_prefetch r_fx_affine_prefetch
#define fx_video_space_write r_fx_video_space_write
#define fx_vram_cache_write r_fx_vram_cache_write
#define get_and_inc_address r_get_and_inc_address
#define video_frame_was_rendered r_video_frame_was_rendered
#define video_framebuffer r_video_framebuffer
#define video_get_address r_video_get_address
#define video_get_dc_value r_video_get_dc_value
#define video_get_fx_accum r_video_get_fx_accum
#define video_get_irq_out r_video_get_irq_out
#define video_init_headless r_video_init_headless
#define video_is_special_address r_video_is_special_address
#define video_is_tiledata_address r_video_is_tiledata_address
#define video_is_tilemap_address r_video_is_tilemap_address
#define video_read r_video_read
#define video_reset r_video_reset
#define video_save r_video_save
#define video_space_read r_video_space_read
#define video_space_write r_video_space_write
#define video_step r_video_step
#define video_touch r_video_touch
#define video_drop_next r_video_drop_next
#define video_write r_video_write
#define warp_mode r_warp_mode
#define MHZ r_MHZ
#define log_video r_log_video
#define enable_midline r_enable_midline
#define opcode_addr r_opcode_addr
#define pcm_reset r_pcm_reset
#define pcm_write_ctrl r_pcm_write_ctrl
#define pcm_read_ctrl r_pcm_read_ctrl
#define pcm_write_rate r_pcm_write_rate
#define pcm_read_rate r_pcm_read_rate
#define pcm_write_fifo r_pcm_write_fifo
#define pcm_is_fifo_almost_empty r_pcm_is_fifo_almost_empty
#define psg_reset r_psg_reset
#define psg_writereg r_psg_writereg
#define vera_spi_read r_vera_spi_read
#define vera_spi_write r_vera_spi_write
#define audio_render r_audio_render

#endif
