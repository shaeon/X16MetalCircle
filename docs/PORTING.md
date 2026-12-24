# Porting notes

## Upstream changes (x16core/)
Files not listed are byte-identical to x16-emulator `15ebcbb`. The port scripts keep the originals in `tools/upstream/`.

| file | change |
|---|---|
| `video.c/h` | `tools/port_video.py`: SDL window/event code removed; compiled twice (`VERA_ROLE_MAIN` here, `VERA_ROLE_RENDER` as `video_render.c`); journal hooks in `video_write/read`; deterministic power-on VRAM; framebuffer accessors |
| `audio.c/h` | `tools/port_audio.py`: SDL audio device replaced by `audio_init(rate, buffers)` and `audio_pull()` called from the sound IRQ |
| `memory.c` | I/O page accesses first call `machine_sync_devices()` |
| `joystick.c` | rewritten without SDL (`joystick_set_pad`) |
| `ieee_intercept.inc`, `kernal_status.inc` | verbatim extracts of upstream `main.c` |
| `files`→`src/fileio.c` | SD image served from the RAM cache; other files are read fully into RAM |

## Dual-VERA journal
The machine core keeps the real VERA state (registers, IRQs, sprite collisions). Every VERA bus write, every side-effecting read
and every batched time step is appended to a lock-free ring (`src/vera_journal.h`). Each renderer core runs an identical replica
(`x16core/video_render.c`, the second renderer is a symbol-renamed copy: `tools/dup_replica.sh`) and renders its bands of 8 lines (`vr_band_is_mine`, 5 of every 8 for the first one).
The core of the second one also makes the sound: the machine core keeps only what a program can read (`x16core/sound_model.c`) and
sends the time and the writes to the chips through a queue of their own (`x16core/sound_queue.c`), which is emptied also while drawing
or waiting for the screen.
If they fall more than two frames behind, the next frame is not drawn (`VJ_DROP`), so that the X16 and its sound keep their speed.
Because the replicas execute exactly the same operations in the same order, raster effects are reproduced. Pages are shown only when
both renderers released them (`src/display.cpp`), so there is no tearing.

## The machine core
`fast6502()` (`x16core/cpu_fast.inc`, written by `tools/cpu/gen_fast.py`) runs the usual instructions of the 65C02 on ordinary memory; the rest
goes through `step6502()`. `tests/host/test_cpu.c` compares both. The devices step only where something can happen by itself (`plan_batch()`
in `machine.c`: end of a line, VIA timers, sound) or before an access to them. With `-DBATCH_TEST` they step after each instruction, as a reference.

## Frame buffer memory
Circle maps it as device memory. `src/fbmem.c` changes its pages to normal non-cacheable, so that stores are joined in bursts
(`fb_fast=0` in `x16.cfg` leaves it as it was). The heading of `x16/temp.csv` has the time to copy a frame both ways.

## Raspberry Pi 5
The firmware neither enlarges the frame buffer nor flips its pages: the display controller does it with a list of ours (`src/pi5plane.cpp`,
`src/kms`), on four 640x480 pages in cached memory, cleaned line by line (`fb_publish`). `src/pi5sound.cpp` corrects the clock of the HDMI
sound. Each start leaves `x16/boot.txt` and, 15 s later, `x16/log.txt`.

## Cores and SD access
FatFs is not re-entrant, so only core 0 touches the SD card. The machine core asks for data through memory hand-over
(`imgcache` chunk requests, staged PRG buffer, disk swap state machine in `machine.c`).

## Video, heat and idle behaviour (latest changes)

* **Video** is fixed at 640x480@60 (`hdmi_group=1`, `hdmi_mode=1`, VIC 1). `src/hdmi_aspect.cpp` rewrites the picture-aspect bits M1:M0
  (4:3 = 01, 16:9 = 10) and VIC=1 of the AVI InfoFrame in the HDMI controller's packet RAM (register layout from the Linux `vc4_hdmi` driver:
  `RAM_PACKET_CONFIG` +0xA0, `RAM_PACKET_STATUS` +0xA4, packets at +0x400 with stride 0x24, AVI = packet 2). It first checks that the packet
  is a valid AVI InfoFrame (type, length, checksum) and does nothing otherwise. `tests/host/test_avi.cpp` runs it against a simulated register file.
* **Idle** (`src/idle.[ch]`): `x16_wait()` yields a few times and then sleeps in `WFE`. The wake-up guarantee is the generic-timer event stream
  (`CNTKCTL_EL1`, ~53 µs). Each secondary core checks it at boot (`x16_core_selftest`), core 0 decides (`x16_idle_verdict`, with rescue `SEV`s);
  if any core fails, `x16_wfe_ok` stays 0 and all waits spin as before. UART log: `idle mode: WFE sleep` or `spin`.
* **YM2151 idle skip** (`ymglue.cpp`): while no channel is keyed on and the output has been exactly 0 for 16384 samples, synthesis is skipped
  (timers and busy flag still advance). `tests/host/test_ym.cpp` shows the output is identical to the reference.
* **Temperature guard** (`kernel.cpp`): every 2 s `CCPUThrottle::GetTemperature()`; at the limit the CPU goes to `CPUSpeedLow`, 3 °C below it it goes up again.

## Test 3
* **Files**: `src/menu.cpp`, `input.cpp`, `settings.cpp` (menu); `cardguard.c` (the Pi's card as the X16's disk); `net/` (network, web, modem);
  `uart16550.c`, `midicard.c`, `midiio.cpp`, `serialcard.c` (cards).
* **Core 0** now runs Circle's scheduler: the network, the web page and the modem are its tasks, and the main loop yields once per pass.
* **Lending the card**: FatFs is blocked for writing at the linker level (`--wrap=disk_write`). `cardguard.c` keeps the list of sectors that must not change
  (boot files, ROM, settings, their directory entries and FAT chains). A write to a protected sector fails; one that changes protected words of a shared
  sector is refused and the X16's next command fails, so that its DOS reports an error. Our own files are written in place, without touching the FAT.
* **Cards**: they cost nothing until a program writes to one of their registers (`g_extras`).
