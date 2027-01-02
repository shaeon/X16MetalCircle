/*
 * machine.c - the Commander X16 machine loop (Pi core 1) and its control API.
 *
 * Derived from x16-emulator src/main.c (BSD 2-clause, (c) Michael Steil and
 * contributors); the loop is restructured for the bare-metal port:
 *
 *  - device stepping is batched: the CPU runs a handful of instructions, then
 *    VIA/VERA/audio/I2C/RTC are advanced by the accumulated clock count.  A hook
 *    in memory.c catches up the devices before every I/O-page ($9Fxx) access, so
 *    software sees exactly the state it would see with per-instruction stepping.
 *    A batch ends where something can happen by itself (the end of a line, a
 *    timer of a VIA, the sound), so an IRQ arrives at the same instruction too.
 *    With the YM2151's IRQ or an expansion card, every BATCH_EXTRAS clocks.
 *  - the VERA is split: this core keeps the register/IRQ/sprite-collision state
 *    ("MAIN" role) and journals every VERA event to a lock-free ring; renderer
 *    replicas on cores 2 and 3 replay it and draw their share of the lines.
 *  - nothing here touches the SD card.  Core 0 owns all FatFs/EMMC access
 *    (machine_service_io) and hands over data through memory.
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdbool.h>

#include "SDL.h"
#include "glue.h"
#include "memory.h"
#include "via.h"
#include "vera_spi.h"
#include "serial.h"
#include "video.h"
#include "audio.h"
#include "i2c.h"
#include "rtc.h"
#include "framesync.h"
#include "sound_model.h"
#include "sound_queue.h"
#include "smc.h"
#include "sdcard.h"
#include "keyboard.h"
#include "joystick.h"
#include "midi.h"
#include "cartridge.h"
#include "serialcard.h"
#include "ieee.h"
#include "ymglue.h"
#include "iso_8859_15.h"
#include "utf8.h"
#include "rom_symbols.h"
#include "cpu/fake6502.h"

#include "machine.h"
#include "platform.h"
#include "idle.h"
#include "imgcache.h"
#include "fileio.h"
#include "files.h"
#include "video_render.h"

/* ------------------------------------------------------------------ */
/* globals formerly defined by upstream main.c                         */
/* ------------------------------------------------------------------ */
bool debugger_enabled = false;
char *paste_text = NULL;
char *clipboard_buffer = NULL;
char paste_text_data[65536];
bool pasting_bas = false;
uint16_t num_banks = 1;
uint16_t num_ram_banks = 64;
bool log_video = false, log_speed = false, log_keyboard = false;
bool warp_mode = false;
bool warp_pastes = false;
bool grab_mouse = false;
echo_mode_t echo_mode = ECHO_MODE_NONE;
bool save_on_exit = false;
bool disable_emu_cmd_keys = false;
bool has_serial = false;
bool no_ieee_intercept = false;
bool has_via2 = false;
gif_recorder_state_t record_gif = RECORD_GIF_DISABLED;
char *gif_path = NULL;
uint8_t *fsroot_path = NULL;
uint8_t *startin_path = NULL;
uint8_t keymap = 0;
bool testbench = false;
bool enable_midline = false;
bool ym2151_irq_support = false;
bool has_midi_card = false;
uint16_t midi_card_addr = 0;
bool using_hostfs = false;
uint8_t MHZ = 8;
int instruction_counter;
SDL_RWops *prg_file;
bool prg_finished_loading;
int prg_override_start = -1;
bool run_after_load = false;
bool pwr_long_press = false;
bool is_gen2 = false;
char window_title[1] = "";

void machine_dump(const char *reason) { (void)reason; }
void main_shutdown(void) {}
void init_audio(void) {}
void stop6502(uint16_t pc, uint8_t op) { (void)pc; (void)op; }
void mouse_state_init(void) { kernal_mouse_enabled = false; }

/* ------------------------------------------------------------------ */
/* state shared with the other cores                                   */
/* ------------------------------------------------------------------ */
static machine_config_t cfg;
static vj_ring_t       *g_ring;
static vj_producer_t    g_prod;
static bool             g_have_renderers;

bool g_extras;                  /* the YM2151's IRQ is on, or a program has set up an expansion card */
extern uint8_t *CART;
extern char *Cartridge_nvram_path;
static volatile int  g_quit, g_pause_req, g_paused, g_reset_req;
static volatile int  g_fast_load = 1, g_user_warp, g_auto_warp;
static volatile int  g_disk_attached, g_activity;
static volatile uint64_t g_frames;
static volatile unsigned g_mhz_req;

/* UI -> machine input ring (single producer: core 0) */
typedef struct { uint8_t type; uint8_t a; int16_t x, y; } in_ev_t;
#define IN_N 512u
static in_ev_t g_in[IN_N];
static volatile uint32_t g_in_head, g_in_tail;

static void in_push(in_ev_t e)
{
	uint32_t h = g_in_head;
	if (h - __atomic_load_n(&g_in_tail, __ATOMIC_ACQUIRE) >= IN_N) {
		return; /* machine not running (paused): drop */
	}
	g_in[h % IN_N] = e;
	__atomic_store_n(&g_in_head, h + 1, __ATOMIC_RELEASE);
}

void machine_post_key(bool down, uint16_t hid) { in_push((in_ev_t){1, down, (int16_t)hid, 0}); }
void machine_post_key_repeat(uint16_t hid) { in_push((in_ev_t){5, 1, (int16_t)hid, 0}); }

/* how a PS/2 keyboard repeats, as set with its command $F3 */
void machine_key_repeat_times(unsigned *delay_us, unsigned *period_us)
{
	uint8_t v = smc_kbd_typematic;
	*delay_us = (((v >> 5) & 3) + 1) * 250000u;
	*period_us = ((8u + (v & 7)) << ((v >> 3) & 3)) * 25000u / 6u;      /* (8 + a) * 2^b / 240 s */
}

void machine_post_mouse(int dx, int dy, uint8_t b, int w)
{
	in_push((in_ev_t){2, b, (int16_t)dx, (int16_t)dy});
	if (w) {
		in_push((in_ev_t){4, 0, (int16_t)w, 0});
	}
}
void machine_post_pad(unsigned slot, bool conn, uint16_t pressed)
{
	in_push((in_ev_t){3, (uint8_t)((slot & 0x7f) | (conn ? 0x80 : 0)), (int16_t)pressed, 0});
}

/* ------------------------------------------------------------------ */
/* disk image + PRG hand-over (core 0 <-> core 1)                      */
/* ------------------------------------------------------------------ */
enum { D_IDLE = 0, D_REQ, D_RETIRE, D_OPENING, D_READY };
static volatile int  g_disk_state = D_IDLE;
static char          g_disk_req_path[256];
static char          g_disk_path[256];       /* currently attached (machine) */
static imgcache_t   *g_cache;                /* active, machine-owned        */
static plat_file    *g_cache_file;
static imgcache_t   *g_retire_cache;         /* handed to core 0 to destroy  */
static plat_file    *g_retire_file;
static imgcache_t   *g_new_cache;            /* produced by core 0           */
static plat_file    *g_new_file;
static imgcache_t *volatile g_active_cache;  /* what core 0 services         */
static size_t        g_cache_budget = 256u << 20;

enum { P_IDLE = 0, P_REQ };
static volatile int g_prg_state = P_IDLE;
static bool g_prg_run;
static char g_prg_name[] = "/x16metal/prg";
static bool prg_done = true;

void machine_request_disk(const char *path)
{
	while (__atomic_load_n(&g_disk_state, __ATOMIC_ACQUIRE) != D_IDLE) {
		machine_service_io();             /* a request under way needs core 0 (us) to finish */
		plat_relax();
	}
	strncpy(g_disk_req_path, path ? path : "", sizeof(g_disk_req_path) - 1);
	g_disk_req_path[sizeof(g_disk_req_path) - 1] = 0;
	__atomic_store_n(&g_disk_state, D_REQ, __ATOMIC_RELEASE);
}

bool machine_disk_ready(void) { return __atomic_load_n(&g_disk_state, __ATOMIC_ACQUIRE) == D_IDLE; }

/* Core 0: everything the X16 wrote goes to the card now */
void machine_flush_disk(void)
{
	imgcache_t *c = __atomic_load_n(&g_active_cache, __ATOMIC_ACQUIRE);
	if (c) {
		imgcache_flush(c);
	}
}
static void card_changed(uint64_t off, const void *data, size_t n)
{
	imgcache_t *c = __atomic_load_n(&g_active_cache, __ATOMIC_ACQUIRE);
	if (c) {
		imgcache_changed(c, off, data, n);
	}
}

/* Core 0 (UI core): read the PRG completely, stage it for the machine core. */
void machine_request_prg(const char *path, bool run)
{
	plat_file *f = plat_fopen(path, false);
	if (!f) {
		plat_log("PRG: cannot open %s\n", path);
		return;
	}
	uint64_t sz = plat_fsize(f);
	uint8_t *buf = (sz > 0 && sz < (4u << 20)) ? malloc((size_t)sz) : NULL;
	if (!buf || plat_fread_at(f, 0, buf, (size_t)sz) != (size_t)sz) {
		plat_log("PRG: read error %s\n", path);
		free(buf);
		plat_fclose(f);
		return;
	}
	plat_fclose(f);
	while (__atomic_load_n(&g_prg_state, __ATOMIC_ACQUIRE) != P_IDLE) {
		plat_relax();
	}
	fileio_stage_mem(g_prg_name, buf, (size_t)sz);
	g_prg_run = run;
	__atomic_store_n(&g_prg_state, P_REQ, __ATOMIC_RELEASE);
}

/* Core 0 main loop body: all SD card access for the disk lives here.
 * Returns true if it did work (the caller then skips idling). */
bool machine_service_io(void)
{
	bool did = false;
	int st = __atomic_load_n(&g_disk_state, __ATOMIC_ACQUIRE);
	if (st == D_RETIRE) {
		if (g_retire_cache) {
			imgcache_destroy(g_retire_cache);
			g_retire_cache = NULL;
		}
		if (g_retire_file) {
			plat_fclose(g_retire_file);
			g_retire_file = NULL;
		}
		if (g_disk_path[0]) {
			plat_card_own_file(Cartridge_nvram_path);
			g_new_file = plat_fopen(g_disk_path, true);
			if (g_new_file) {
				g_new_cache = imgcache_create(g_new_file, g_cache_budget);
				if (!g_new_cache) {
					plat_fclose(g_new_file);
					g_new_file = NULL;
				}
			}
			if (!g_new_cache) {
				plat_log("disk: cannot open %s\n", g_disk_path);
				g_disk_path[0] = 0;
			}
		}
		__atomic_store_n(&g_disk_state, D_READY, __ATOMIC_RELEASE);
		return true;
	}
	imgcache_t *c = __atomic_load_n(&g_active_cache, __ATOMIC_ACQUIRE);
	if (c) {
		did = imgcache_service(c);
	}
	return did;
}

uint64_t machine_journal_stalls(void) { return g_have_renderers ? g_prod.stalls : 0; }
uint16_t machine_pc(void) { return regs.pc; }
bool machine_has_renderers(void) { return g_have_renderers; }

unsigned machine_disk_cache_percent(void)
{
	imgcache_t *c = __atomic_load_n(&g_active_cache, __ATOMIC_ACQUIRE);
	return c ? imgcache_loaded_percent(c) : 0;
}
bool machine_disk_attached(void) { return g_disk_attached; }
bool machine_activity(void) { return g_activity; }
bool machine_warping(void) { return warp_mode; }
uint64_t machine_frames(void) { return g_frames; }
bool machine_is_paused(void) { return g_paused; }

void machine_request_reset(void) { g_reset_req = 1; }
void machine_request_pause(bool p) { g_pause_req = p; }
void machine_request_quit(void) { g_quit = 1; }
void machine_set_fast_load(bool on) { g_fast_load = on; }
void machine_set_mhz(unsigned m) { g_mhz_req = m; }
void machine_set_cache_mb(unsigned mb) { g_cache_budget = (size_t)(mb ? mb : 256) << 20; }

/* ---- options ---------------------------------------------------------------- */
volatile unsigned g_scanlines;
volatile bool     g_midline;
static volatile int      g_cpu816, g_refresh, g_rtc_new;
static volatile unsigned g_ram_req;
static uint8_t           g_rtc[7];
extern bool nvram_dirty;
extern uint8_t nvram[0x40];
extern volatile bool cartridge_nvram_dirty;

void machine_set_options(bool c816, bool midline, bool ym_irq)
{
	g_cpu816 = c816;
	g_midline = midline;
	ym2151_irq_support = ym_irq;
	g_refresh = 1;
}
void machine_set_ram(unsigned banks) { g_ram_req = banks; }

/* With a valid checksum the KERNAL takes the layout (plus 1) from the NVRAM: byte 11, or 24
 * in the second profile. Only while the machine is paused. */
void machine_set_keymap(unsigned index)
{
	keymap = (uint8_t)index;
	uint8_t sum = 0;
	for (int i = 0; i < 0x1f; i++) {
		sum += nvram[i];
	}
	if (sum != nvram[0x1f]) {
		return;                           /* never set up: it asks the emulator */
	}
	uint8_t *b = &nvram[(nvram[0] & 1) ? 24 : 11];
	nvram[0x1f] += (uint8_t)(index + 1 - *b);
	*b = (uint8_t)(index + 1);
	nvram_dirty = true;
}

void machine_set_scanlines(unsigned level) { g_scanlines = level; g_refresh = 1; }
void machine_refresh(void) { g_refresh = 1; }

void machine_set_rtc(const uint8_t d[7])
{
	if (__atomic_load_n(&g_rtc_new, __ATOMIC_ACQUIRE)) {
		return;                           /* the last one is still on its way */
	}
	memcpy(g_rtc, d, sizeof g_rtc);
	__atomic_store_n(&g_rtc_new, 1, __ATOMIC_RELEASE);
}
void machine_get_rtc(uint8_t d[7]) { rtc_get(d); }

bool machine_take_nvram(uint8_t out[64])
{
	if (!nvram_dirty) {
		return false;
	}
	nvram_dirty = false;
	memcpy(out, nvram, 64);
	return true;
}

bool machine_insert_cart(const char *path)
{
	machine_save_cart();
	const char *ext = file_find_extension(path, NULL);
	bool ok = (ext && !strcasecmp(ext, ".bin") ? cartridge_load_bin(path) : cartridge_load(path, false)) && CART;
	if (ok && !plat_card_lent()) {
		for (int i = 0; i < CART_MAX_BANKS; i++) {     /* its battery-backed RAM needs its file from the start */
			if (cartridge_get_bank_type((uint8_t)(32 + i)) >= CART_BANK_UNINITIALIZED_NVRAM) {
				cartridge_nvram_dirty = true;
			}
			if (i + 32 == 255) {
				break;
			}
		}
		machine_save_cart();
	}
	return ok;
}
void machine_eject_cart(void)
{
	machine_save_cart();
	cartridge_unload();
}
bool machine_cart_info(char *desc, unsigned n)
{
	if (!CART) {
		return false;
	}
	cartridge_get_desc(desc, n);
	return true;
}
bool machine_save_cart(void)
{
	return CART && cartridge_nvram_dirty && cartridge_save_nvram();
}

static void apply_options(void)           /* machine core, at a frame boundary */
{
	g_extras |= ym2151_irq_support;
	if (g_refresh) {
		g_refresh = 0;
		if (g_have_renderers) {
			vj_push(&g_prod, VJ_WARP, warp_mode);   /* makes the renderers draw everything again */
		}
	}
	if (__atomic_load_n(&g_rtc_new, __ATOMIC_ACQUIRE)) {
		if (!rtc_user_set) {
			rtc_set(g_rtc);
		}
		__atomic_store_n(&g_rtc_new, 0, __ATOMIC_RELEASE);
	}
}

/* machine side of the hand-over, run at frame boundaries / while paused */
static void machine_reset_all(void);

static void apply_disk_requests(void)
{
	int st = __atomic_load_n(&g_disk_state, __ATOMIC_ACQUIRE);
	if (st == D_REQ) {
		sdcard_detach();
		fileio_unregister_image();
		__atomic_store_n(&g_active_cache, NULL, __ATOMIC_RELEASE);
		g_retire_cache = g_cache;
		g_retire_file = g_cache_file;
		g_cache = NULL;
		g_cache_file = NULL;
		g_disk_attached = 0;
		strncpy(g_disk_path, g_disk_req_path, sizeof(g_disk_path) - 1);
		__atomic_store_n(&g_disk_state, D_RETIRE, __ATOMIC_RELEASE);
	} else if (st == D_READY) {
		g_cache = g_new_cache;
		g_cache_file = g_new_file;
		g_new_cache = NULL;
		g_new_file = NULL;
		if (g_cache) {
			fileio_register_image(g_disk_path, g_cache);
			__atomic_store_n(&g_active_cache, g_cache, __ATOMIC_RELEASE);
			sdcard_set_path(g_disk_path);
			g_disk_attached = sdcard_attached;
		}
		__atomic_store_n(&g_disk_state, D_IDLE, __ATOMIC_RELEASE);
		machine_reset_all();   /* a new card means a fresh boot */
	}
	if (__atomic_load_n(&g_prg_state, __ATOMIC_ACQUIRE) == P_REQ) {
		if (prg_file) {
			SDL_RWclose(prg_file);
			prg_file = NULL;
		}
		prg_file = SDL_RWFromFile(g_prg_name, "rb");
		prg_finished_loading = false;
		prg_override_start = -1;
		run_after_load = g_prg_run;
		prg_done = (prg_file == NULL);
		pasting_bas = false;
		paste_text = NULL;
		__atomic_store_n(&g_prg_state, P_IDLE, __ATOMIC_RELEASE);
		machine_reset_all();
	}
}

/* ------------------------------------------------------------------ */
/* VERA journal hooks (called from video.c, MAIN role)                 */
/* ------------------------------------------------------------------ */
void vera_main_hook_write(uint8_t reg, uint8_t value)
{
	if (g_have_renderers) {
		vj_push_write(&g_prod, reg, value);
	}
}
void vera_main_hook_read(uint8_t reg)
{
	if (g_have_renderers) {
		vj_push_read(&g_prod, reg);
	}
}

/* ------------------------------------------------------------------ */
/* reset / nmi / paste                                                 */
/* ------------------------------------------------------------------ */
void machine_reset(void)
{
	i2c_reset_state();
	ieee_init();
	memory_reset();
	vera_spi_init();
	via1_init();
	if (has_via2) {
		via2_init();
	}
	if (g_have_renderers) {
		vj_push(&g_prod, VJ_RESET, MHZ);
	}
	video_reset();
	mouse_state_init();
	regs.is65c816 = g_cpu816;
	reset6502(regs.is65c816);
	midi_serial_init();
	serialcard_reset();
	g_extras = ym2151_irq_support;
}

void machine_nmi(void) { nmi6502(); }

void machine_paste(char *s, bool handle_free)
{
	if (s) {
		paste_text = s;
		if (handle_free) {
			clipboard_buffer = s;
		}
		pasting_bas = true;
		if (warp_pastes) {
			warp_mode = true;
		}
	}
}

void machine_toggle_warp(void) { g_user_warp = !g_user_warp; }

static uint32_t g_old_ticks, g_pending_irq_check;
static uint16_t g_prompt_irq;      /* IRQ vector ($0314) when BASIC first asked for input */

static void machine_reset_all(void)
{
	if (g_mhz_req) {
		MHZ = (uint8_t)g_mhz_req;
		g_mhz_req = 0;
	}
	if (g_ram_req) {
		num_ram_banks = (uint16_t)g_ram_req;
		g_ram_req = 0;
	}
	g_prompt_irq = 0;
	machine_reset();
	g_old_ticks = clockticks6502;
}

/* ------------------------------------------------------------------ */
/* batched device stepping                                             */
/* ------------------------------------------------------------------ */
#define BATCH_EXTRAS 24u
static uint32_t g_batch = 1;   /* clocks that the CPU can run from g_old_ticks before the next step */
static bool g_new_frame;       /* a frame finished during a device step       */
static bool g_irq_line;
static bool g_io_touched;
static bool g_in_sync;

static bool extras_irq(void)
{
	return (ym2151_irq_support && YM_irq()) || (has_midi_card && midi_serial_irq()) ||
	       (has_serial_card && serialcard_irq());
}
static __attribute__((noinline)) void step_extras(uint32_t clocks)
{
	if (ym2151_irq_support) {
		audio_render();                   /* its timers advance as its samples are made */
	}
	if (has_midi_card) {
		midi_serial_step((int)clocks);
	}
	if (has_serial_card) {
		serialcard_step(clocks);
	}
}

static inline bool compute_irq(void)
{
	return video_get_irq_out() || via1_irq() || (has_via2 && via2_irq()) || (__builtin_expect(g_extras, 0) && extras_irq());
}

static inline void plan_batch(void)
{
	uint32_t n = video_next_event(MHZ), m = via1_next_event();
	n = m < n ? m : n;
	m = audio_next_event();
	n = m < n ? m : n;
	if (has_via2 && (m = via2_next_event()) < n) {
		n = m;
	}
	if (__builtin_expect(g_extras || has_serial, 0) && n > BATCH_EXTRAS) {
		n = BATCH_EXTRAS;
	}
#ifdef BATCH_TEST                         /* the reference of the tests: a step after each instruction */
	n = 1;
#endif
	g_batch = n;
}

static void step_devices(uint32_t clocks)
{
	via1_step(clocks);
	vera_spi_step(MHZ, clocks);
	if (has_serial) {
		serial_step(clocks);
	}
	if (has_via2) {
		via2_step(clocks);
	}
	if (g_have_renderers) {
		vj_push_step(&g_prod, clocks);
	}
	g_new_frame |= video_step(MHZ, clocks, false);
	/* i2c_step() only reacts to changes of the port pins, which happen on VIA
	 * writes (each preceded by a sync), so once per batch is equivalent to once
	 * per clock. */
	if (clocks) {
		i2c_step();
	}
	rtc_step(clocks);
	audio_step(clocks);
	if (__builtin_expect(g_extras, 0)) {      /* rarely there: one test for all of them */
		step_extras(clocks);
	}
}

void machine_sync_devices(void)
{
	if (g_in_sync) {
		return;
	}
	g_in_sync = true;
	uint32_t clocks = clockticks6502 - g_old_ticks;
	if (clocks) {
		g_old_ticks = clockticks6502;
		step_devices(clocks);
	}
	g_io_touched = true;
	g_in_sync = false;
}

/* ------------------------------------------------------------------ */
/* input, pacing, frame boundary                                       */
/* ------------------------------------------------------------------ */
static void drain_input(void)
{
	uint32_t t = g_in_tail, h = __atomic_load_n(&g_in_head, __ATOMIC_ACQUIRE);
	static uint8_t buttons;
	bool mouse = false;
	while (t != h) {
		in_ev_t e = g_in[t % IN_N];
		t++;
		switch (e.type) {
		case 1:
			handle_keyboard(e.a != 0, 0, (SDL_Scancode)(uint16_t)e.x);
			break;
		case 5:                              /* a key held down; not if the X16 has not read the last one */
			if (i2c_kbd_buffer_empty()) {
				handle_keyboard(true, 0, (SDL_Scancode)(uint16_t)e.x);
			}
			break;
		case 2: {
			mouse = true;
			if (e.x || e.y) {
				mouse_move(e.x, e.y);
			}
			for (int b = 0; b < 3; b++) {
				bool was = buttons & (1 << b), now = e.a & (1 << b);
				if (now && !was) {
					mouse_button_down(b);
				} else if (!now && was) {
					mouse_button_up(b);
				}
			}
			buttons = e.a;
			break;
		}
		case 3:
			joystick_set_pad(e.a & 0x7f, (e.a & 0x80) != 0, (uint16_t)e.x);
			break;
		case 4:
			mouse_set_wheel((int8_t)e.x);
			mouse = true;
			break;
		}
	}
	__atomic_store_n(&g_in_tail, t, __ATOMIC_RELEASE);
	if (mouse) {
		mouse_send_state();   /* one packet per frame, as upstream: without it the SMC never sees the mouse */
	}
}

static uint64_t g_deadline;
static volatile unsigned g_load_pct;
static uint64_t g_load_t0, g_load_wait;
/* for the clock governor: work done since core 0 last asked */
static uint64_t g_work_t0;
static uint32_t g_work_us, g_work_frames, g_work_late;
void machine_take_work(uint32_t *us, uint32_t *frames, uint32_t *late)
{
	*frames = __atomic_exchange_n(&g_work_frames, 0, __ATOMIC_ACQUIRE);
	*us = __atomic_exchange_n(&g_work_us, 0, __ATOMIC_RELAXED);
	*late = __atomic_exchange_n(&g_work_late, 0, __ATOMIC_RELAXED);
}
/* a frame has just ended late: the clock cannot wait for the next look at the load,
 * because the sound that is ready lasts for some 30 ms */
bool machine_is_late(void) { return __atomic_load_n(&g_work_late, __ATOMIC_RELAXED) != 0; }
unsigned machine_load_pct(void) { return g_load_pct; }
#define FRAME_US (framesync_period_ns() / 1000)   /* what a frame lasts: see framesync.h */

static void pace_reset(void) { g_deadline = plat_micros(); }

/* Automatic warp is for LOAD at the BASIC prompt. A program that is already running
 * its own show (own IRQ handler, or sound) must keep its speed when it reads the disk:
 * in warp the picture freezes and the music races. */
static inline uint16_t irq_vector(void) { return (uint16_t)(RAM[0x0314] | RAM[0x0315] << 8); }

static bool warp_allowed(void)
{
	return g_prompt_irq && irq_vector() == g_prompt_irq && audio_is_quiet();
}

static volatile bool g_at_prompt;
bool machine_at_prompt(void) { return g_at_prompt; }

static void update_warp(void)
{
	g_at_prompt = warp_allowed();
	/* The LED alone is not enough: after an error, CMDR-DOS makes it blink until the next command */
	static uint32_t blocks;
	static uint64_t last;
	if (blocks != sdcard_blocks) {
		blocks = sdcard_blocks;
		last = g_frames;
	}
	bool auto_w = g_fast_load && activity_led && g_frames - last < 10 && warp_allowed();
	bool want = g_user_warp || auto_w;
	g_auto_warp = auto_w;
	g_activity = activity_led != 0;
	if (want != warp_mode) {
		warp_mode = want;
		if (g_have_renderers) {
			vj_push(&g_prod, VJ_WARP, want);
		}
		pace_reset();
	}
}

/* The renderers are more than two frames behind (too hot, too much to draw, or the screen does not
 * flip): the next frame is not drawn. Better to lose some pictures than to slow down the X16 and
 * its sound, which is what a full journal does. */
static uint32_t g_ends[2];                /* where the last two frames end in the journal */
static uint32_t g_dropped;
unsigned machine_take_dropped(void) { return __atomic_exchange_n(&g_dropped, 0, __ATOMIC_RELAXED); }

static void drop_if_behind(void)
{
	if (!warp_mode && g_frames > 4) {
		uint32_t lag = g_prod.head - vj_min_tail(g_ring), two = g_prod.head - g_ends[0];
		if (lag > two + 256) {            /* (the renderers tell where they are every 256 events) */
			vj_push(&g_prod, VJ_DROP, 0);
			vj_publish(&g_prod);
			__atomic_fetch_add(&g_dropped, 1, __ATOMIC_RELAXED);
		}
	}
	g_ends[0] = g_ends[1];
	g_ends[1] = g_prod.head;
}

/* returns true if the machine should keep running */
static bool frame_boundary(void)
{
	g_frames++;
	if (g_have_renderers) {
		vj_flush_step(&g_prod);
		vj_publish(&g_prod);
		drop_if_behind();
	}
	if (!warp_mode) {
		sound_journal_frame();
		uint64_t now = plat_micros();
		if (g_work_t0 && now - g_work_t0 < 1000000) {
			__atomic_fetch_add(&g_work_us, (uint32_t)(now - g_work_t0), __ATOMIC_RELAXED);
			if (now > g_deadline + FRAME_US + 2000) {
				__atomic_fetch_add(&g_work_late, 1, __ATOMIC_RELAXED);
			}
			__atomic_fetch_add(&g_work_frames, 1, __ATOMIC_RELEASE);
		}
	}
	update_warp();
	drain_input();
	apply_options();
	apply_disk_requests();
	if (g_reset_req) {
		g_reset_req = 0;
		machine_reset_all();
	}
	if (g_pause_req) {
		if (g_have_renderers) {
			vj_publish(&g_prod);
		}
		g_paused = 1;
		unsigned pause_spins = 0;
		while (g_pause_req && !g_quit) {
			apply_disk_requests();
			if (g_reset_req) {
				g_reset_req = 0;
				machine_reset_all();
			}
			x16_wait(&pause_spins);          /* menu open: sleep until resumed */
		}
		g_paused = 0;
		apply_options();
		g_old_ticks = clockticks6502;
		pace_reset();
	}
	{
		uint64_t now = plat_micros();
		if (now - g_load_t0 >= 1000000) {      /* once a second: busy = time not spent waiting */
			uint64_t span = now - g_load_t0;
			g_load_pct = span && g_load_t0 ? (unsigned)(100 - (g_load_wait * 100 / span)) : 0;
			g_load_t0 = now;
			g_load_wait = 0;
		}
	}
	if (!warp_mode) {
		g_deadline = framesync_deadline(g_deadline);
		uint64_t now = plat_micros();
		if (now + 50000 < g_deadline + 0) {
			g_deadline = now;                    /* clock jumped back */
		}
		if (now > g_deadline + 50000) {
			g_deadline = now;                    /* fell behind: resync */
		} else {
			uint64_t w0 = plat_micros();
			for (;;) {                           /* wait for the next frame slot: sleep, then spin the last 120 us */
				uint64_t t = plat_micros();
				if (t >= g_deadline) {
					break;
				}
				if (g_deadline - t > 120) {
					x16_sleep_hint();
				} else {
					plat_relax();
				}
			}
			g_load_wait += plat_micros() - w0;
		}
	} else {
		pace_reset();
	}
	g_work_t0 = plat_micros();
	return !g_quit;
}

/* ------------------------------------------------------------------ */
/* init and the main loop                                              */
/* ------------------------------------------------------------------ */
#include "kernal_status.inc"
#include "ieee_intercept.inc"

void machine_init(const machine_config_t *c)
{
	cfg = *c;
	num_ram_banks = (uint16_t)(c->ram_banks ? c->ram_banks : 64);
	MHZ = (uint8_t)(c->mhz ? c->mhz : 8);
	keymap = (uint8_t)c->keymap;
	g_fast_load = c->fast_load;
	if (c->rom && c->rom_size) {
		memcpy(ROM, c->rom, c->rom_size < (unsigned)ROM_SIZE ? c->rom_size : (unsigned)ROM_SIZE);
	}
	g_have_renderers = c->renderers > 0;
	if (g_have_renderers) {
		g_ring = (vj_ring_t *)calloc(1, sizeof(vj_ring_t));   /* ordinary heap: NOT the disk-cache arena */
		if (!g_ring) {
			g_have_renderers = false;
		} else {
			vj_ring_init(g_ring, c->renderers);
			vj_producer_init(&g_prod, g_ring);
			sound_queue_enable(true);
		}
	}
	plat_card_hooks(card_changed, machine_flush_disk);
	memory_init();
	joystick_init();
	rtc_init(false);
	if (c->nvram) {
		memcpy(nvram, c->nvram, 64);
	}
	machine_set_options(c->cpu816, c->midline, c->ym_irq);
	audio_init(c->audio_rate ? c->audio_rate : 48000, c->audio_buffers ? (int)c->audio_buffers : 8);
}

vj_ring_t *machine_journal(void) { return g_ring; }

void machine_run(void)
{
	machine_reset_all();
	instruction_counter = 0;
	pace_reset();
	uint32_t irq_line = 0;
	(void)irq_line;
	g_irq_line = false;
	plan_batch();

	for (;;) {
		if (smc_requested_reset) {
			machine_reset_all();
		}

		if (!g_irq_line && !waiting && !pasting_bas && !regs.is65c816 && regs.pc < 0xFEA8) {
			const unsigned n = fast6502(g_old_ticks + g_batch);     /* several at once, up to the next device step */
			if (n) {
				instruction_counter += n;
				goto stepped;
			}
		}

		if (regs.pc >= 0xFEA8 && handle_ieee_intercept()) {
			/* intercept consumed no CPU time but may have changed state */
			g_io_touched = true;
			continue;
		}

		instruction_counter += waiting ^ 0x1;
		if (waiting && !g_irq_line) {
			/* WAI: nothing can happen before the next device step, so go
			 * straight to the end of the batch instead of clock by clock */
			uint32_t d = clockticks6502 - g_old_ticks;
			clockticks6502 += d < g_batch ? g_batch - d : 1;
		} else {
			step6502();
		}

stepped:
		if (clockticks6502 - g_old_ticks >= g_batch) {
			machine_sync_devices();
		}
		if (g_io_touched) {
			do {
				g_io_touched = false;
				plan_batch();
				if (clockticks6502 - g_old_ticks >= g_batch) {
					machine_sync_devices();     /* (it happened in the instruction that touched them) */
				}
			} while (g_io_touched);
			g_irq_line = compute_irq();
		}
		if (g_new_frame) {
			g_new_frame = false;
			if (!frame_boundary()) {
				break;
			}
			g_irq_line = compute_irq();
			plan_batch();
		}
		if (g_irq_line) {
			irq6502();
		}

		if (regs.pc == 0xffff) {
			/* CPU ran away; stay alive so the menu still works */
			regs.pc = 0xfffc; /* will be reloaded by reset */
			machine_reset_all();
		}

		if (regs.pc >= 0xff68 && (!is_gen2 || regs.k == 0) && is_kernal()) {
			if (regs.pc == 0xff68) {
				kernal_mouse_enabled = !!regs.a;
			}
			if (regs.pc == 0xffcf) {
				if (!g_prompt_irq) {
					g_prompt_irq = irq_vector();
				}
				if (prg_file && !prg_done) {
					int loadlen;
					if (prg_override_start >= 0) {
						loadlen = snprintf(paste_text_data, sizeof(paste_text_data),
						                   "LOAD\":*\",%d,1,$%04X\r", ieee_unit, prg_override_start);
					} else {
						loadlen = snprintf(paste_text_data, sizeof(paste_text_data),
						                   "LOAD\":*\",%d,1\r", ieee_unit);
					}
					paste_text = paste_text_data;
					prg_done = true;
					if (run_after_load) {
						if (prg_override_start >= 0) {
							snprintf(paste_text_data + loadlen, sizeof(paste_text_data) - loadlen,
							         "SYS$%04X\r", prg_override_start);
						} else {
							snprintf(paste_text_data + loadlen, sizeof(paste_text_data) - loadlen, "RUN\r");
						}
					}
				}
				if (paste_text) {
					pasting_bas = true;
					if (warp_pastes) {
						warp_mode = true;
					}
				}
			}
		}

		while (pasting_bas && BRAM[NDX - 0xa000] < 10 && !(regs.status & 0x04)) {
			uint32_t c;
			int e = 0;
			if (paste_text[0] == '\\' && paste_text[1] == 'X' && paste_text[2] && paste_text[3]) {
				uint8_t hi = strtol((char[]){paste_text[2], 0}, NULL, 16);
				uint8_t lo = strtol((char[]){paste_text[3], 0}, NULL, 16);
				c = hi << 4 | lo;
				paste_text += 4;
			} else {
				paste_text = utf8_decode(paste_text, &c, &e);
				c = iso8859_15_from_unicode(c);
			}
			if (c && !e) {
				BRAM[KEYD - 0xa000 + BRAM[NDX - 0xa000]] = c;
				BRAM[NDX - 0xa000]++;
			} else {
				pasting_bas = false;
				paste_text = NULL;
				clipboard_buffer = NULL;
			}
		}
	}

	if (g_have_renderers) {
		vj_push(&g_prod, VJ_QUIT, 0);
		vj_publish(&g_prod);
	}
}
