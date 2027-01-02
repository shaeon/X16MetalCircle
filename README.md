# X16MetalCircle

[*Leer en español*](README_es.md)

Bare-metal **Commander X16** emulator for the Raspberry Pi 3, 4 and 5: a port of the [X16Community x16-emulator](https://github.com/X16Community/x16-emulator) on top of Rene Stange's [Circle](https://github.com/rsta2/circle) library, in the style of [ZXMetalCircle](https://github.com/shaeon/ZXMetalCircle).

It does not need Linux: the Pi boots straight into the emulator from the SD card.

First port to the Raspberry Pi: **Fernando Mosquera** ([benitoss](https://github.com/benitoss)). Improvements and current version: **Shaeon (Carlos Palmero)** ([shaeon](https://github.com/shaeon)).

**Telegram group**: questions, tests and news at <https://t.me/x16MetalCircle>

> **Version 1.0.5 test 1 (January 2027).** Tested on a Raspberry Pi 3, a Raspberry Pi 4 and a Raspberry Pi 5. WiFi, MIDI over USB and GPIO, and the USB serial adapter have not been confirmed on real boards yet: reports are welcome.

## Thanks

- To **Michael Steil** and the **X16Community**, for **x16-emulator**, the original emulator that this is a port of.
- To **Frank van den Hoef**, for **VERA**, the X16's video and sound chip, and its emulation.
- To **MooingLemur** (MIDI and serial cards) and **Stephen Horn** (cartridges).
- To **Mike Chambers** and **Paul Robson**, for the 65C02 processor.
- To **Aaron Giles**, for **ymfm**, the sound of the YM2151.
- To **Rene Stange**, for **Circle**, on which everything is built, and to **Stephan Mühlstrasser**, for **circle-stdlib**.
- To **David Murray** (The 8-Bit Guy), for the idea of the Commander X16.
- To **Bernhard Schelling** and **Steve Folta** (**TinySoundFont**) and **Tim Brechbill** (**TimGM6mb**), for the MIDI synthesizer and its sounds.
- To **Bo Zimmerman**, for **Zimodem**, the model for the modem.
- To **Jouni Malinen** and others (**wpa_supplicant**) and **ChaN** (**FatFs**).
- To the **RetroWiki** group (https://www.retrowiki.es), for their help and for keeping the community alive.
- And to all who test it, report faults and help.

The credits and the licence can also be seen in the emulator itself: F12, System, "About X16MetalCircle...".

## What it does

- **Menu** with F12 (or Start+Select on a gamepad), in English and Spanish (it starts in English: System page, "Language"), in pages: Home, Disks, Machine, Picture, Pads, Network, Cards and System. It opens on the page where it was closed, settings are saved as they are changed, and the ones that need a restart are marked. The X16 pauses while it is open, and the Pi goes down to its lowest clock.
- **The X16's disk**, chosen in Disks:
  - an **image** (`.img`, FAT32, the same as x16-emulator's), kept in RAM and read ahead in the background;
  - or **the Pi's own card**, whole, with no image. The files the Pi needs to start, the ROM and the settings cannot be changed or deleted from the X16, and it cannot read the WiFi passwords. The card must be FAT32 with an MBR partition table.
- **Machine**: up to 2 MB of banked RAM, 65C02 or 65C816, `.crt` cartridges (with their NVRAM) and `.bin` ones (like x16-emulator's `-cartbin`), the clock and its NVRAM, and the YM2151 interrupt.
- **Programs**: `.prg` files loaded straight from the menu, and fast loading from BASIC.
- **Picture**: 640×480 at 60 Hz (4:3 or 16:9), or the TV and monitor modes up to 1080p, with a sharp, soft or very soft picture, equal pixels and scan lines. If the new mode cannot be seen, the old one comes back by itself after 15 seconds. The X16 can follow the display's refresh (up to 0.8 % faster) so that motion is smooth, or keep its exact speed.
- **Sound** through HDMI (as it comes) or the 3.5 mm jack (the Pi 5 has none), with volume.
- **Keyboard, mouse and four USB gamepads**, each one on the port you choose, with a button test and reassignment. On the Logitech K400 Plus, F1-F12 can work without the Fn key (Machine page).
- **Network** by cable or 2.4 GHz WiFi: it sets the X16's clock, and has a **web page** (`http://x16metalcircle.local/`, or the address in the menu):
  - **files**: upload (showing how much is done and left, or by dropping them), download, rename, copy, move, replace and delete, make folders and edit texts. Clicking a `.img`, a `.prg` or a cartridge opens it in the X16;
  - **settings**: the options of the menu, and restarting or turning off the Pi;
  - **log** (off by default): what the emulator writes down, and a speed test of the network.
  - The files that the Pi needs are hidden and protected, and those with passwords can neither be seen nor downloaded. What the web page allows is chosen in the Network page.
  - **It has no password until you set one** (Network page): anyone on your network can use it. It is plain HTTP: do not open it to the internet.
- **Updates from GitHub** (System page): it looks for the last version published here, downloads it over HTTPS making sure that it is GitHub, checks the whole package and copies only what changes. Your settings, the ROM, disks and programs stay as they are; if `config.txt` or `excluir.txt` bring changes, the new one is left beside yours as `.nuevo`. It can also look by itself when starting (off by default) and go back to the version before.
- **MIDI card** (at $9F60): with a General MIDI synthesizer inside the emulator (any `.sf2` file works), a USB MIDI device, or GPIO14 (pin 8) at 31250 baud.
- **Serial and network card** (at $9FE0): a modem with AT commands over the Pi's network (`ATDT"host:port"`, `+++`, `ATH`; `ATA6400` waits for calls on that port), and an RS-232 port through a USB serial adapter. `x16/TERM.PRG` is a very small terminal to try it.
- **Less heat**: the Pi's clock is only as fast as the program needs, with a temperature limit. `x16/temp.csv` logs temperature, clock and load, and the exact second of any gap in the sound (off by default: it is turned on in System).

## Install

1. Get the card's files: from [Releases](../../releases) when there is one, from the latest build in [Actions](../../actions) ("Artifacts"; you need to be logged in to GitHub), or build them yourself (below).
2. Copy them to a FAT32 card.
3. Copy the **X16 ROM** as `x16/rom.bin`. It is **not included**: it is the `rom.bin` that comes with [x16-emulator's releases](https://github.com/X16Community/x16-emulator/releases) (tested with R49).
4. Copy your disk images and programs anywhere on the card, and choose them with F12.

On the Pi 4 and the Pi 5, use the HDMI connector next to the power socket. On the Pi 5, the sound only comes out there.

| Board | File |
|---|---|
| Pi 3, 3B+, Zero 2 W | `kernel8.img` |
| Pi 4, 400 | `kernel8-rpi4.img` |
| Pi 5, 500 | `kernel_2712.img` |

The same card works in all of them.

If it stops at start-up, it may be the network: put a file `x16/x16.cfg` on the card with a single line, `net_mode=0`, and tell us.

```
x16/rom.bin          the X16 ROM (you put it there)
x16/gm.sf2           sounds of the MIDI synthesizer
x16/TERM.PRG         small terminal for the modem
x16/x16.cfg          settings (written by the emulator)
x16/nvram.bin        memory of the X16's clock
x16/temp.csv         temperature log
excluir.txt          files not shown in the menu or the web page
certs/               certificates to make sure that it is GitHub
update/              packages of the installed version and the one before
firmware/            firmware of the Pi's WiFi chip
wpa_supplicant.conf  your WiFi networks (written by the menu)
x16/wifi.txt         if the WiFi does not connect: what happened (without passwords)
```

## Build

With `aarch64-none-elf` GCC (13 to 15), git, make and network access the first time:

```
./build.sh        # Pi 3, Pi 4 and Pi 5
./build.sh 4      # only the Pi 4
```

It downloads circle-stdlib v21 and the Pi's firmware, builds everything and leaves the card in `sdcard/`. If there is a `roms/rom.bin`, it is embedded in the kernel: do not share that kernel.

`tests/host/run_tests.sh` runs the tests on a PC: the disk cache, the renderers, the clock, the synchronisation with the display, the fast path of the processor, the cards' UARTs, the protection of the Pi's card and the installation of updates. `tests/net/update_server.py` stands in for GitHub to try them in QEMU. `tests/net/web_test.py` tries the web page of a running emulator.

## How it works

| Core | Job |
|---|---|
| 0 | USB, menu, SD card, network and sound output |
| 1 | the X16: processor and chips |
| 2 | drawing: it replays what the X16 sends to VERA and draws five of every eight bands of lines |
| 3 | drawing the other three, and making the sound |

More in [`docs/PORTING.md`](docs/PORTING.md), with the changes from x16-emulator. Work notes (in Spanish): [`PROGRESO.md`](PROGRESO.md).

## Known gaps

- Not ported from x16-emulator: debugger, GIF and WAV capture, host file system and screenshots.
- MIDI input works only with a USB device.
- The interlaced and NTSC modes of VERA are hardly tested.
- The HDMI mode, the network, the sound output and the disk cache size change after restarting the Pi (the menu says so).

## AI assistance and resources

Parts of this emulator were developed with the assistance of Claude (Anthropic), used for code, tests, debugging and documentation. Access to Claude was provided by Advanced Computer Trading, S.L. (actsl.com), which also authorises the publication of this work under the license below. Design decisions and final review: Shaeon (Carlos Palmero). Tests on real hardware: Fernando Mosquera and jakebullet70 (Raspberry Pi 4).

## License

Copyright (C) 2026 Fernando Mosquera and Shaeon (Carlos Palmero).

This program is free software: you can redistribute it and/or modify it under the terms of the **GNU General Public License** as published by the Free Software Foundation, either **version 3** of the License, or (at your option) any later version. See [LICENSE](LICENSE).

Third-party code keeps its own copyright notices and licenses:

- x16-emulator: BSD 2-Clause ([`x16core/LICENSE.x16emu`](x16core/LICENSE.x16emu)).
- `src/kms`, the display controller of the Pi 5: from BMC64 (Randy Rossi, <https://github.com/randyrossi/bmc64>), written by aminch for BMA800XL, GPL 3, by way of ZXMetalCircle.
- ymfm: BSD 3-Clause ([`x16core/ymfm/LICENSE`](x16core/ymfm/LICENSE)).
- TinySoundFont: MIT ([`x16core/tsf/LICENSE`](x16core/tsf/LICENSE)).
- Mbed TLS: Apache 2.0 or GPL v2 or later ([`third_party/mbedtls/LICENSE`](third_party/mbedtls/LICENSE)). The root certificates (`boot/certs/cacert.pem`) are Mozilla's: MPL 2.0.
- Circle: GPL v3; wpa_supplicant: BSD (both downloaded by `build.sh`).
- TimGM6mb (`extras/gm.sf2`): GPL v2 ([`extras/gm.sf2-LICENSE.txt`](extras/gm.sf2-LICENSE.txt)).

The Raspberry Pi firmware and the WiFi firmware are downloaded by `build.sh`, are not free software and keep their own licences. The X16 ROM is not included and belongs to its authors.

## Disclaimer

This project is provided **"as is", without warranty of any kind**, express or implied, including but not limited to the warranties of merchantability and fitness for a particular purpose. In no event shall the authors or contributors be liable for any claim, damages or other liability arising from the use of this software, of the hardware it runs on, or of any connected equipment (including anything wired to the GPIO pins). Use it at your own risk.

Commander X16 and Raspberry Pi are trademarks of their respective owners. This project is not affiliated with or endorsed by them.
