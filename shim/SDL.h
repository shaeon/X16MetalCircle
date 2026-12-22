/*
 * SDL.h - minimal SDL2 compatibility shim for the bare-metal X16 port
 *
 * The retained X16 emulator core files (memory.c, keyboard.c, sdcard.c, ...)
 * were written against SDL2. This header provides *only* the handful of types
 * and functions they actually use, implemented on top of the platform layer
 * (fileio.c, platform.h). There is no SDL in the binary.
 *
 * SDL scancodes are USB HID usage IDs, which is exactly what the Circle USB
 * keyboard driver reports, so USB key codes can be passed straight through.
 *
 * License: 2-clause BSD (same as the X16 emulator)
 */
#ifndef X16METAL_SDL_SHIM_H
#define X16METAL_SDL_SHIM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t  Uint8;
typedef int8_t   Sint8;
typedef uint16_t Uint16;
typedef int16_t  Sint16;
typedef uint32_t Uint32;
typedef int32_t  Sint32;
typedef uint64_t Uint64;
typedef int64_t  Sint64;

#define SDL_min(a, b) (((a) < (b)) ? (a) : (b))
#define SDL_max(a, b) (((a) > (b)) ? (a) : (b))
#define SDL_abs(x)    ((x) < 0 ? -(x) : (x))
#define SDL_free(p)   free(p)

/* ---- RWops: a thin wrapper over the platform file layer (fileio.c) ---- */

#define RW_SEEK_SET 0
#define RW_SEEK_CUR 1
#define RW_SEEK_END 2

struct x16file;
typedef struct SDL_RWops {
	struct x16file *f;
} SDL_RWops;

SDL_RWops *SDL_RWFromFile(const char *file, const char *mode);
size_t     SDL_RWread(SDL_RWops *ctx, void *ptr, size_t size, size_t maxnum);
size_t     SDL_RWwrite(SDL_RWops *ctx, const void *ptr, size_t size, size_t num);
Sint64     SDL_RWseek(SDL_RWops *ctx, Sint64 offset, int whence);
Sint64     SDL_RWtell(SDL_RWops *ctx);
Sint64     SDL_RWsize(SDL_RWops *ctx);
int        SDL_RWclose(SDL_RWops *ctx);
size_t     SDL_WriteU8(SDL_RWops *ctx, Uint8 value);

/* ---- time ---- */
Uint32 SDL_GetTicks(void);                 /* milliseconds, from platform */
Uint64 SDL_GetPerformanceCounter(void);    /* microseconds, from platform */
Uint64 SDL_GetPerformanceFrequency(void);  /* always 1000000 */

/* ---- audio lock (used by audio.c around the ring buffer) ---- */
typedef uint32_t SDL_AudioDeviceID;
void SDL_LockAudioDevice(SDL_AudioDeviceID dev);
void SDL_UnlockAudioDevice(SDL_AudioDeviceID dev);

/* ---- keyboard ---- */
typedef int32_t SDL_Keycode;
typedef enum {
	SDL_SCANCODE_UNKNOWN = 0,
	SDL_SCANCODE_A = 4, SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D,
	SDL_SCANCODE_E, SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H,
	SDL_SCANCODE_I, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L,
	SDL_SCANCODE_M, SDL_SCANCODE_N, SDL_SCANCODE_O, SDL_SCANCODE_P,
	SDL_SCANCODE_Q, SDL_SCANCODE_R, SDL_SCANCODE_S, SDL_SCANCODE_T,
	SDL_SCANCODE_U, SDL_SCANCODE_V, SDL_SCANCODE_W, SDL_SCANCODE_X,
	SDL_SCANCODE_Y, SDL_SCANCODE_Z,                              /* 4..29  */
	SDL_SCANCODE_1 = 30, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
	SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8,
	SDL_SCANCODE_9, SDL_SCANCODE_0,                              /* 30..39 */
	SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_BACKSPACE,
	SDL_SCANCODE_TAB, SDL_SCANCODE_SPACE, SDL_SCANCODE_MINUS,
	SDL_SCANCODE_EQUALS, SDL_SCANCODE_LEFTBRACKET,
	SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_BACKSLASH,           /* 40..49 */
	SDL_SCANCODE_NONUSHASH = 50, SDL_SCANCODE_SEMICOLON,
	SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_GRAVE, SDL_SCANCODE_COMMA,
	SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH, SDL_SCANCODE_CAPSLOCK,
	SDL_SCANCODE_F1 = 58, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4,
	SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
	SDL_SCANCODE_F9, SDL_SCANCODE_F10, SDL_SCANCODE_F11, SDL_SCANCODE_F12, /* 58..69 */
	SDL_SCANCODE_PRINTSCREEN = 70, SDL_SCANCODE_SCROLLLOCK, SDL_SCANCODE_PAUSE,
	SDL_SCANCODE_INSERT, SDL_SCANCODE_HOME, SDL_SCANCODE_PAGEUP,
	SDL_SCANCODE_DELETE, SDL_SCANCODE_END, SDL_SCANCODE_PAGEDOWN,
	SDL_SCANCODE_RIGHT, SDL_SCANCODE_LEFT, SDL_SCANCODE_DOWN,
	SDL_SCANCODE_UP,                                             /* 70..82 */
	SDL_SCANCODE_NUMLOCKCLEAR = 83, SDL_SCANCODE_KP_DIVIDE,
	SDL_SCANCODE_KP_MULTIPLY, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_PLUS,
	SDL_SCANCODE_KP_ENTER,
	SDL_SCANCODE_KP_1 = 89, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3,
	SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_6,
	SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9,
	SDL_SCANCODE_KP_0, SDL_SCANCODE_KP_PERIOD,                   /* 83..99 */
	SDL_SCANCODE_NONUSBACKSLASH = 100, SDL_SCANCODE_APPLICATION,
	SDL_SCANCODE_CLEAR = 156,
	SDL_SCANCODE_INTERNATIONAL1 = 135,
	SDL_SCANCODE_LCTRL = 224, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_LALT,
	SDL_SCANCODE_LGUI, SDL_SCANCODE_RCTRL, SDL_SCANCODE_RSHIFT,
	SDL_SCANCODE_RALT, SDL_SCANCODE_RGUI                         /* 224..231 */
} SDL_Scancode;

#ifdef __cplusplus
}
#endif

#endif
