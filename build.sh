#!/bin/bash
#
# build.sh - builds X16MetalCircle for the Raspberry Pi 3 / Zero 2 W (kernel8.img) and
# the Raspberry Pi 4 / 400 (kernel8-rpi4.img) and the Raspberry Pi 5 / 500 (kernel_2712.img),
# and assembles an SD card folder (./sdcard) with the firmware files. One card works in all.
#
# Needs: a GCC for "aarch64-none-elf" in PATH (13.x - 15.x), git, make, and
#        network access once.
#
# Usage: ./build.sh            all three, incremental
#        ./build.sh 4          only the Pi 4 (or 3, or 5)
#        CLEAN=1 ./build.sh    from scratch
#        QEMU=1 ./build.sh     kernels without sound for QEMU, in ./qemu
#
# Put the X16 ROM next to the build as roms/rom.bin to embed it, or copy it to
# x16/rom.bin on the SD card (it is looked up there first).
#
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
WORK="${WORK:-$ROOT/build}"
PREFIX="${PREFIX:-aarch64-none-elf-}"
JOBS="${JOBS:-$(nproc)}"
CSTDLIB_TAG="${CSTDLIB_TAG:-v21}"             # circle-stdlib v21 = Circle Step51.1.1
FIRMWARE=0641c5bf25d185d5bf25d8dcafd1da6dc8fdbf68   # the firmware that Circle Step51 was tested with
KERNEL_MB=8                                   # code+data+bss reserve (disk cache is heap)
TARGETS="${*:-3 4 5}"

command -v "${PREFIX}gcc" >/dev/null || { echo "Missing ${PREFIX}gcc in PATH"; exit 1; }
[ "$CLEAN" = 1 ] && rm -rf "$WORK"/r[345] "$WORK"/x16-r[345]
mkdir -p "$WORK"; WORK="$(cd "$WORK" && pwd)"

SRC="$WORK/circle-stdlib"
[ -d "$SRC" ] || git clone --depth 1 -b "$CSTDLIB_TAG" https://github.com/smuehlst/circle-stdlib.git "$SRC"
[ -f "$SRC/libs/circle/Rules.mk" ] && [ -f "$SRC/libs/circle-newlib/configure" ] ||
	git -C "$SRC" submodule update --init --depth 1 libs/circle libs/circle-newlib
# WiFi: wpa_supplicant, and the firmware of the chip (goes to the card, not into the kernel)
[ -f "$SRC/libs/circle/addon/wlan/hostap/wpa_supplicant/Makefile.circle" ] ||
	git -C "$SRC/libs/circle" submodule update --init --depth 1 addon/wlan/hostap
WFW="$SRC/libs/circle/addon/wlan/firmware"
[ -s "$WFW/brcmfmac43456-sdio.clm_blob" ] || make -C "$WFW" firmware ||
	echo "WARNING: no WiFi firmware (see $WFW/Makefile); the cable works without it"
for e in bin txt clm_blob; do                 # the Pi 5 has the same chip and looks for its own names
	[ -s "$WFW/brcmfmac43455-sdio.$e" ] && cp "$WFW/brcmfmac43455-sdio.$e" "$WFW/brcmfmac43455-sdio.raspberrypi,5-model-b.$e"
done

OUT="$ROOT/sdcard"; mkdir -p "$OUT/x16"

for R in $TARGETS; do
	case "$R" in 3) KERNEL=kernel8.img;; 4) KERNEL=kernel8-rpi4.img;; 5) KERNEL=kernel_2712.img;; *) echo "Unknown target $R (3, 4 or 5)"; exit 1;; esac
	S="$WORK/r$R"; C="$S/libs/circle"
	# (.done2: folders built with the first order, FatFs after newlib, are made again)
	if [ ! -f "$S/.done2" ]; then
		rm -rf "$S"; cp -a "$SRC" "$S"
		# FatFs with fast seek and UTF-8 names. Before anything is compiled: newlib keeps FatFs's
		# file structure inside its own, and with another size every fopen() ends in an assertion
		FFC="$C/addon/fatfs/ffconf.h"
		sed -i -e 's/#define FF_USE_FASTSEEK\t0/#define FF_USE_FASTSEEK\t1/' \
		       -e 's/#define FF_LFN_UNICODE\t0/#define FF_LFN_UNICODE\t2/' \
		       -e 's/#define FF_STRF_ENCODE\t0/#define FF_STRF_ENCODE\t3/' "$FFC"
		[ "$(grep -c "define FF_USE_FASTSEEK.1\|define FF_LFN_UNICODE.2\|define FF_STRF_ENCODE.3" "$FFC")" = 3 ] ||
			{ echo "The options of FatFs could not be changed (ffconf.h)"; exit 1; }
		# multi-core; heap buckets so freed big blocks are reused; USB FIQ on the Pi 3 only
		OPT="-o ARM_ALLOW_MULTI_CORE -o HEAP_BLOCK_BUCKET_SIZES=0x40,0x400,0x1000,0x4000,0x10000,0x40000,0x80000,0x100000,0x200000,0x400000,0x800000,0x1000000,0x2000000"
		[ "$R" = 3 ] && OPT="$OPT -o USE_USB_FIQ"
		echo "Pi $R: building newlib and Circle (a few minutes)..."
		( cd "$S" && ./configure -r "$R" -p "$PREFIX" --kernel-max-size "$KERNEL_MB" $OPT ) > "$S/configure.log" 2>&1
		make -C "$S" newlib MAKEINFO=true > "$S/newlib.log" 2>&1 || { tail -40 "$S/newlib.log"; exit 1; }
		HDRS=$(cd "$S" && printf 'include Makefile\nprint-hdrs:\n\t@echo $(CIRCLE_NEWLIB_HEADERS)\n' | make -s -f - print-hdrs)
		for D in lib lib/usb lib/input lib/fs lib/sound lib/sched lib/net addon/SDCard addon/fatfs addon/qemu; do
			make -C "$C/$D" EXTRAINCLUDE="$HDRS" -j"$JOBS" >> "$S/circle.log" 2>&1 || { tail -40 "$S/circle.log"; exit 1; }
		done
		touch "$S/.done2"
	fi
	JOBS="$JOBS" "$ROOT/tools/circle/patch_circle.sh" "$C" >> "$S/circle.log" 2>&1 || { tail -40 "$S/circle.log"; exit 1; }
	# Unplugging a USB device on the Pi 3 and Zero 2 W (Circle 51.1), from ZXMetalCircle: with a transfer
	# half way, the stopped channel interrupted twice and Circle halted (dwhcidevice.cpp, "pStageData != 0"),
	# and the transfer went back to the queue of a device that was gone. With the patch only the channels
	# of that device are stopped, and the queue is emptied afterwards. (The Pi 4 and 5 use another controller.)
	if [ "$R" = 3 ] && ! grep -q "AbortActiveChannels (CUSBDevice" "$C/include/circle/usb/dwhcidevice.h"; then
		patch -d "$C" -p1 -s < "$ROOT/tools/circle/dwhci_zxmc_unplug.patch" ||
			{ echo "dwhci_zxmc_unplug.patch does not apply to Circle"; exit 1; }
		make -C "$C/lib/usb" -j"$JOBS" >> "$S/circle.log" 2>&1 || { tail -40 "$S/circle.log"; exit 1; }
	fi
	# each model has its own objects
	B="$WORK/x16-r$R"; [ "$QEMU" = 1 ] && B="$B-qemu"; mkdir -p "$B"
	for D in Makefile src x16core shim tools roms third_party; do [ -e "$ROOT/$D" ] && cp -au "$ROOT/$D" "$B/"; done
	[ "$QEMU" = 1 ] && ! grep -q X16_QEMU "$B/Makefile" && echo "DEFINE += -DX16_QEMU" >> "$B/Makefile"
	make -C "$B" CIRCLESTDLIB="$S" -j"$JOBS"
	if [ "$QEMU" = 1 ]; then mkdir -p "$ROOT/qemu"; cp "$B/$KERNEL" "$ROOT/qemu/"; else cp "$B/$KERNEL" "$OUT/"; fi
done
[ "$QEMU" = 1 ] && exit 0

# ARM stub of the Pi 4 (interrupt controller set-up)
if [[ " $TARGETS " == *" 4 "* ]]; then
	make -C "$WORK/r4/libs/circle/boot" armstub64 > "$WORK/armstub.log" 2>&1 || { cat "$WORK/armstub.log"; exit 1; }
	cp "$WORK/r4/libs/circle/boot/armstub8-rpi4.bin" "$OUT/"
fi

# SD card contents
cp "$ROOT/boot/config.txt" "$ROOT/boot/cmdline.txt" "$ROOT/boot/excluir.txt" "$OUT/"
FW="$WORK/firmware"; mkdir -p "$FW"
for f in bootcode.bin start.elf fixup.dat start4.elf fixup4.dat LICENCE.broadcom \
         bcm2711-rpi-4-b.dtb bcm2711-rpi-400.dtb bcm2711-rpi-cm4.dtb \
         bcm2712-rpi-5-b.dtb bcm2712d0-rpi-5-b.dtb bcm2712-d-rpi-5-b.dtb bcm2712-rpi-500.dtb \
         bcm2712-rpi-cm5-cm5io.dtb bcm2712-rpi-cm5l-cm5io.dtb bcm2712-rpi-cm5-cm4io.dtb bcm2712-rpi-cm5l-cm4io.dtb \
         overlays/bcm2712d0.dtbo; do
	mkdir -p "$FW/overlays" "$OUT/overlays"
	[ -s "$FW/$f" ] || curl -fsSL -o "$FW/$f" "https://github.com/raspberrypi/firmware/raw/$FIRMWARE/boot/$f" ||
		{ rm -f "$FW/$f"; echo "WARNING: download $f by hand into $FW"; continue; }
	cp "$FW/$f" "$OUT/$f"
done
mkdir -p "$OUT/certs"; cp "$ROOT/boot/certs/cacert.pem" "$OUT/certs/"
mkdir -p "$OUT/firmware"; cp "$WFW"/brcmfmac434* "$OUT/firmware/" 2>/dev/null || true
cp "$ROOT"/extras/gm.sf2* "$ROOT/tools/term/TERM.PRG" "$OUT/x16/"
[ -f "$ROOT/roms/rom.bin" ] && cp "$ROOT/roms/rom.bin" "$OUT/x16/"
echo
echo "Done: copy the contents of $OUT to a FAT32 SD card."
echo "Put disk images (.img) and .prg files anywhere, e.g. in x16/; choose them with F12."
