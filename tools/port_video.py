#!/usr/bin/env python3
"""
port_video.py - derive x16core/video.c and video.h from upstream x16-emulator.

The only modifications made to the upstream VERA model are:
  1. SDL window/renderer/event code removed (output goes through vera_hooks.h).
  2. Role split. The same file is compiled twice:
       VERA_ROLE_MAIN   - runs with the CPU. Keeps all VERA *state* (registers,
                          VRAM, IRQs, sprite collisions) but does not render
                          layers or compose pixels.
       VERA_ROLE_RENDER - replica driven by the VERA bus journal. Renders only
                          its share of the scanlines into a private framebuffer.
  3. VRAM power-on fill is deterministic (so main and replicas agree).
  4. Journal hooks on the VERA register accesses that change VERA state.

Usage: tools/port_video.py tools/upstream/video.c.orig x16core/video.c
"""
import re, sys

src = open(sys.argv[1]).read()

def cut_function(text, name):
    """Remove a top-level function (return type may be on the previous line)."""
    m = re.search(r'(?m)^(?:(?:static\s+)?(?:void|bool|int|uint\d+_t)\s*\n)?' + re.escape(name) + r'\s*\(', text)
    if not m:
        sys.exit("port_video: function not found: " + name)
    end = text.find("\n}\n", m.start())
    if end < 0:
        sys.exit("port_video: no end for " + name)
    return text[:m.start()] + "/* [x16metal] " + name + "() removed */\n" + text[end + 3:]

def replace_once(text, old, new):
    if text.count(old) != 1:
        sys.exit("port_video: expected exactly one match for:\n" + old[:120])
    return text.replace(old, new)

# ---- includes -------------------------------------------------------------
for inc in ['#include "debugger.h"\n', '#include "gif.h"\n', '#include "icon.h"\n',
            '#include "joystick.h"\n', '#include "keyboard.h"\n']:
    src = replace_once(src, inc, "")
src = replace_once(src, '#ifdef __EMSCRIPTEN__\n#include "emscripten.h"\n#endif\n\n#ifndef __EMSCRIPTEN__\n#define STB_IMAGE_WRITE_IMPLEMENTATION\n#include "stb_image_write.h"\n#endif\n',
                   '#include "vera_hooks.h"\n')

# ---- SDL objects ----------------------------------------------------------
src = replace_once(src, "static SDL_Window *window;\nstatic SDL_Renderer *renderer;\nstatic SDL_Texture *sdlTexture;\nstatic bool is_fullscreen = false;\n", "")
src = replace_once(src, "#ifndef __EMSCRIPTEN__\nstatic uint8_t png_buffer[SCREEN_WIDTH * SCREEN_HEIGHT * 3];\n#endif\n\nstatic GifWriter gif_writer;\n", "")
src = replace_once(src, "#ifdef __APPLE__\n#define LSHORTCUT_KEY SDL_SCANCODE_LGUI\n#define RSHORTCUT_KEY SDL_SCANCODE_RGUI\n#else\n#define LSHORTCUT_KEY SDL_SCANCODE_LCTRL\n#define RSHORTCUT_KEY SDL_SCANCODE_RCTRL\n#endif\n", "")

# ---- functions that only exist for the SDL front end ------------------------
for fn in ["mousegrab_toggle", "video_init", "video_update", "video_end", "video_update_title", "stop6502"]:
    src = cut_function(src, fn)
# screenshot() is wrapped in #ifndef __EMSCRIPTEN__ ... #endif
m = re.search(r'#ifndef __EMSCRIPTEN__\nstatic void\nscreenshot\(void\)', src)
if not m:
    sys.exit("port_video: screenshot() not found")
end = src.find("\n#endif\n", m.start())
src = src[:m.start()] + "/* [x16metal] screenshot() removed */\n" + src[end + 8:]

# ---- deterministic VRAM power-on pattern -------------------------------------
src = replace_once(src,
"	for (int i = 0; i < 128 * 1024; i++) {\n		video_ram[i] = rand();\n	}\n",
"	vera_fill_power_on_vram(video_ram, 128 * 1024);\n")

# ---- render_line: role split ---------------------------------------------------
src = replace_once(src,
"	if (sprite_line_enable) {\n		render_sprite_line(eff_y);\n	}\n",
"""#if defined(VERA_ROLE_RENDER)
	/* Replica: another renderer owns this line. All the per-line *state*
	 * above (eff_y_fp history, layer enable history) was still updated. */
	if (!vr_line_is_mine(y)) {
		s_pos_x_p = s_pos_x;
		return;
	}
#endif
#if defined(VERA_ROLE_MAIN)
	/* Machine core: only sprite *collisions* are CPU-visible (VSYNC IRQ
	 * collision bits), so run the sprite pass only when a sprite has a
	 * collision mask. Layers and pixel composition happen on the renderer
	 * cores from the journal. */
	if (sprite_line_enable) {
		for (int i = 0; i < NUM_SPRITES; i++) {
			if (sprite_properties[i].sprite_collision_mask) {
				render_sprite_line(eff_y);
				break;
			}
		}
	}
	return;
#endif
	if (sprite_line_enable) {
		render_sprite_line(eff_y);
	}
""")

# ---- journal hooks (machine core only) --------------------------------------------
src = replace_once(src,
"	check_not_readonly(reg);\n\n	switch (reg & 0x1F) {\n		case 0x00:\n			if (fx_2bit_poly",
"	check_not_readonly(reg);\n	VERA_HOOK_WRITE(reg & 0x1F, value);\n\n	switch (reg & 0x1F) {\n		case 0x00:\n			if (fx_2bit_poly")
src = replace_once(src,
"	check_not_writeonly(reg);\n\n	switch (reg & 0x1F) {\n		case 0x00: return io_addr[io_addrsel] & 0xff;",
"	check_not_writeonly(reg);\n	if (!debugOn) {\n		VERA_HOOK_READ(reg & 0x1F);\n	}\n\n	switch (reg & 0x1F) {\n		case 0x00: return io_addr[io_addrsel] & 0xff;")

# ---- accessors used by the renderer cores / presenter -----------------------------------
src += """

/* ---- x16metal additions -------------------------------------------------- */

const uint8_t *
video_framebuffer(void)
{
	return framebuffer;
}

/* Called right after video_step() returned new_frame: was this frame rendered
 * in full? (warp mode skips most frames, exactly as upstream does.) */
bool
video_frame_was_rendered(void)
{
	return !(warp_mode && ((frame_count - 1) & 63));
}

void
video_init_headless(void)
{
	memset(framebuffer, 0, sizeof(framebuffer));
}
"""
open(sys.argv[2], "w").write(src)

# ---- video.h -----------------------------------------------------------------------------------
h = open(sys.argv[1].replace("video.c.orig", "video.h.orig")).read()
h = replace_once(h, "bool video_init(int window_scale, float screen_x_scale, char *quality, bool fullscreen, float opacity);\n", "void video_init_headless(void);\nconst uint8_t *video_framebuffer(void);\nbool video_frame_was_rendered(void);\n")
h = replace_once(h, "bool video_update(void);\nvoid video_end(void);\n", "")
h = replace_once(h, "void video_update_title(const char* window_title);\n", "")
open(sys.argv[2].replace("video.c", "video.h"), "w").write(h)
print("ok")
