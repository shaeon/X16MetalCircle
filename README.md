# x16metal — Commander X16 for the Raspberry Pi 3 and 4, bare metal

A bare-metal port of the [X16Community x16-emulator](https://github.com/X16Community/x16-emulator)
built on [Circle](https://github.com/rsta2/circle) (via circle-stdlib), in the style of
[ZXMetalCircle](https://github.com/shaeon/ZXMetalCircle). No Linux, no SDL: the Pi boots straight into the emulator.

> **Status: test 2 (22-Dec-2026).** One card for the Pi 3 / 3B+ / Zero 2 W (`kernel8.img`) and the Pi 4 / 400
> (`kernel8-rpi4.img`). Both kernels boot in QEMU with ROM R49 (on its Pi 4 without USB); sound, the clock governor and the
> Pi 4's USB, SD card and HDMI can only be checked on real boards.

## What you get

* **Menu (F12 or gamepad Start+Select)**: resume, **load a disk image (.img)**, **load a PRG**, eject, reset, settings.
  The emulator pauses while the menu is open. Both file choices use a folder browser over the SD card.
* **Disk images**: the chosen `.img` (FAT32 SD-card image, as used by the X16 emulator) is the emulated SD card.
  It is cached in RAM (default 256 MB) and read ahead in the background, so accesses after the first seconds never wait for the SD card. Writes are written back.
* **PRG loading**: the file is read into RAM at once and served to the X16's KERNAL through the emulator's IEEE `LOAD":*"` path; with *Run after load* it also types `RUN` (or the `SYS` start address) for you. Works with or without a disk image.
* **Fast loading**: boot is not delayed by USB (it is initialised after the X16 is already running); the ROM can be built in;
  and while the X16 drive LED is on (disk access) the emulation switches to warp speed automatically (Settings → Fast loading).
* **Four cores**
  | core | job |
  |---|---|
  | 0 | USB, menu, SD card + disk cache service, page flipping, audio interrupt |
  | 1 | the X16: 65C02, VIAs, SMC/I²C/RTC, VERA registers, audio mixing, pacing |
  | 2, 3 | VERA renderers: each replays the VERA bus journal and draws every other band of 4 lines |
* Audio over the 3.5 mm jack (PWM) or HDMI.
* **Video**: always 640x480 @ 60 Hz (CEA VIC 1, `hdmi_group=1` / `hdmi_mode=1`, 1:1 pixels). Settings → Video picks the **aspect flag** that is
  sent to the monitor in the HDMI AVI InfoFrame (VIC = 1 in both cases), and it takes effect at once, no reboot:
  * 4:3 — picture aspect ratio bits M1:M0 = 0:1;
  * 16:9 — M1:M0 = 1:0, so the monitor/TV stretches the same 640x480 picture to 16:9 (pixels are no longer square).
  The InfoFrame is patched in the HDMI controller's packet RAM only if the firmware's packet is a valid AVI InfoFrame (checksum verified); it is re-checked once a second.
  If the monitor is in DVI mode there is no InfoFrame and the menu says *not available*. Some TVs ignore the flag for VIC 1.
  HDMI audio needs a true HDMI signal: `hdmi_drive=2` and `hdmi_force_edid_audio=1` are in the shipped `config.txt` and are added automatically when you pick HDMI audio.
* **Input**
  * USB keyboard (F12 = menu).
  * USB mouse: movement and 3 buttons plus wheel go to the X16's mouse port (programs enable it through the KERNAL `MOUSE_CONFIG`).
  * USB gamepads / joysticks: two slots, hot-pluggable. Known pads (Xbox, PlayStation, Switch…) use their named buttons; *generic* HID
    joysticks use button 1–8 = A B X Y L R Select Start. The D-pad, hat switch or left stick give the directions. Start+Select opens the menu.
* **Speed**: the 65C02 core and memory map are built as one unit with RAM/ROM fast paths, the VERA data ports and I²C are not stepped
  per access, and the VERA journal is published in batches. The main menu shows *X16 core load* (100 % = the Pi cannot keep up with 8 MHz).
* **Heat**
  * *Clock*: the ARM clock is as low as the running program allows (Settings → ARM clock: automatic / minimum / maximum). It starts at the
    minimum, rises when the busiest core goes over 80 %, goes to the maximum when a frame ends late, and only comes down after 20 quiet seconds. Settings → Temperature limit (75 °C) takes 100 MHz off every 2 s while it is too hot.
  * *Unchanged frames* are not drawn again; `WAI` is skipped to the next device step; FX register writes do not redraw the line; the frame buffer is RGB565.
  * Idle cores sleep in `WFE`; the YM2151 is not synthesised while it is silent.
  * *Log*: `x16/temp.csv` gets a line every 10 s (temperature, clock, load of each core, late frames); it can be turned off in Settings.
* **Smooth motion**: the X16 makes 59.52 frames per second and the display shows 60, so one frame was repeated about every two seconds. Settings → Speed:
  *follow the display* (default) measures the refresh and runs the X16 up to 0.8 % faster, one frame per refresh; *exact* keeps the real speed. The sound is resampled to match.
* **Fast loading** (warp while the drive LED is on) only works for loads from BASIC: a program with its own IRQ handler or with sound keeps its speed.

## SD card layout

```
bootcode.bin start*.elf fixup*.dat bcm2711*.dtb armstub8-rpi4.bin config.txt cmdline.txt
kernel8.img kernel8-rpi4.img                                            (from ./build.sh → sdcard/)
x16/rom.bin        X16 ROM, 512 KB  (not included — get it from the X16 releases; or put it in roms/ before building to embed it)
x16/*.img          your disk images (any folder works)
x16/*.prg          your programs
x16/x16.cfg        written by the emulator (settings, last image)
```

## Build

Install the Arm GNU Toolchain (`aarch64-none-elf`, 13–15) and run `./build.sh`. It downloads circle-stdlib v21, builds newlib and
Circle for the Pi 3 and the Pi 4 (multi-core on; `./build.sh 4` for just one), builds the emulator and writes `sdcard/`. Copy that folder to a FAT32 card.
`make CIRCLESTDLIB=…` rebuilds just the emulator.

## Testing (host)

`tests/host/run_tests.sh` builds the portable core with gcc and a tiny 65C02 test ROM (`tools/mkrom.py`) that sets up a
bitmap layer and a line-interrupt raster effect, then checks:

* the disk cache (demand read, write-back) — **pass**;
* one VERA renderer and two renderers produce bit-identical frames over repeated runs — **pass**.

## Known gaps

* Pi 4: use the HDMI connector next to the power socket. The 16:9 flag is written only when chosen.
* The PRG/IEEE path (Load PRG file) was not tried with the real ROM.
* Device stepping is batched (≤ 24 CPU clocks): a timer-driven IRQ can arrive up to ~3 µs late. All I/O accesses are exact.
* Not ported: debugger, YM2151 IRQ mode, cartridges/MIDI, GIF/WAV capture, host file system (`-fsroot`), screenshot, NVRAM persistence.
* Interlaced/NTSC VERA output modes are rendered but untested with the two-renderer split.
* Audio device (PWM vs HDMI), RAM size, keymap and cache size changes need a reboot (Settings → *Reboot Pi now*, highlighted when a change is pending).

See `docs/PORTING.md` for the architecture and the list of changes against upstream.

## Licence

x16metal glue: GPL-3.0-or-later. Upstream emulator: BSD 2-clause (`x16core/LICENSE.x16emu`); ymfm: BSD (`x16core/ymfm/LICENSE`);
Circle/circle-stdlib: GPL-3.0 / their own licences.

## AI assistance

The changes of test 1 were made with the help of Claude (Anthropic).
