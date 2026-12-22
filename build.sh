#!/bin/bash
#
# build.sh - builds x16metal (kernel8.img) for the Raspberry Pi 3 / Zero 2 W and
# assembles an SD card folder (./sdcard) with the firmware files.
#
# Needs: Arm GNU Toolchain "aarch64-none-elf" in PATH (13.x - 15.x), git, make,
#        python3 or sh (for the replica object copy), and network access once.
#
# Usage: ./build.sh            incremental
#        CLEAN=1 ./build.sh    from scratch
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
KERNEL_MB=8                                   # code+data+bss reserve (disk cache is heap)

command -v "${PREFIX}gcc" >/dev/null || { echo "Missing ${PREFIX}gcc (Arm GNU Toolchain, aarch64-none-elf) in PATH"; exit 1; }

mkdir -p "$WORK"
SRC="$WORK/circle-stdlib"
if [ ! -d "$SRC" ]; then
	git clone --depth 1 -b "$CSTDLIB_TAG" https://github.com/smuehlst/circle-stdlib.git "$SRC"
fi
[ -f "$SRC/libs/circle/Rules.mk" ] && [ -f "$SRC/libs/circle-newlib/configure" ] ||
	git -C "$SRC" submodule update --init --depth 1 libs/circle libs/circle-newlib

C="$SRC/libs/circle"
# FatFs fast seek: random access into multi-GB images without walking the FAT chain
grep -q "define FF_USE_FASTSEEK.1" "$C/addon/fatfs/ffconf.h" ||
	sed -i 's/#define FF_USE_FASTSEEK\t0/#define FF_USE_FASTSEEK\t1/' "$C/addon/fatfs/ffconf.h"

[ "$CLEAN" = 1 ] && { rm -f "$SRC/Config.mk"; }
if [ ! -f "$C/lib/libcircle.a" ] || [ ! -f "$SRC/install/aarch64-none-circle/lib/libc.a" ]; then
	# multi-core + USB FIQ (Pi 3); heap buckets so freed big blocks are reused
	( cd "$SRC" && ./configure -r 3 -p "$PREFIX" --kernel-max-size "$KERNEL_MB" \
		-o ARM_ALLOW_MULTI_CORE -o USE_USB_FIQ \
		-o HEAP_BLOCK_BUCKET_SIZES=0x40,0x400,0x1000,0x4000,0x10000,0x40000,0x80000,0x100000,0x200000,0x400000,0x800000,0x1000000,0x2000000 )
	echo "Building newlib (a few minutes)..."
	make -C "$SRC" newlib MAKEINFO=true -j"$JOBS" > "$WORK/newlib.log" 2>&1 || { tail -40 "$WORK/newlib.log"; exit 1; }
fi
# Circle libraries (what circle-stdlib's "circle" target does, minus the WiFi stack we do not use)
if [ ! -f "$C/addon/qemu/libqemusupport.a" ] || [ ! -f "$C/lib/sound/libsound.a" ]; then
	HDRS=$(make -s -C "$SRC" -f Makefile -f - print-hdrs <<'EOT'
print-hdrs:
	@echo $(CIRCLE_NEWLIB_HEADERS)
EOT
)
	( cd "$C" && EXTRAINCLUDE="$HDRS" ./makeall --nosample )
	for D in addon/SDCard addon/fatfs addon/qemu lib/sound; do
		make -C "$C/$D" EXTRAINCLUDE="$HDRS" -j"$JOBS"
	done
fi

[ "$CLEAN" = 1 ] && make -C "$ROOT" CIRCLESTDLIB="$SRC" clean || true
make -C "$ROOT" CIRCLESTDLIB="$SRC" -j"$JOBS"

# SD card contents
OUT="$ROOT/sdcard"; mkdir -p "$OUT/x16"
cp "$ROOT/kernel8.img" "$OUT/"
cp "$ROOT/boot/config.txt" "$ROOT/boot/cmdline.txt" "$OUT/"
FW="$WORK/firmware"
if [ ! -f "$FW/bootcode.bin" ]; then
	mkdir -p "$FW"
	for f in bootcode.bin start.elf fixup.dat; do
		curl -fsSL -o "$FW/$f" "https://github.com/raspberrypi/firmware/raw/master/boot/$f" || echo "download $f manually"
	done
fi
cp "$FW"/bootcode.bin "$FW"/start.elf "$FW"/fixup.dat "$OUT/" 2>/dev/null || true
[ -f "$ROOT/roms/rom.bin" ] && cp "$ROOT/roms/rom.bin" "$OUT/x16/"
echo
echo "Done: copy the contents of $OUT to a FAT32 SD card."
echo "Put disk images (.img) and .prg files anywhere, e.g. in x16/; choose them with F12."
