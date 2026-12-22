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
(`x16core/video_render.c`, the second renderer is a symbol-renamed copy: `tools/dup_replica.sh`) and renders lines `(y/4) % 2 == index`.
Because the replicas execute exactly the same operations in the same order, raster effects are reproduced. Pages are shown only when
both renderers released them (`src/display.cpp`), so there is no tearing.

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
* **Temperature guard** (`kernel.cpp`): every 2 s `CCPUThrottle::GetTemperature()`; at the limit the CPU goes to `CPUSpeedLow`, 5 °C below it back to maximum.
