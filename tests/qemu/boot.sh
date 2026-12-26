#!/bin/bash
#
# boot.sh [card folder] - starts the Pi 3 kernel in QEMU and fails if it stops half way.
#
# It makes a card with the files of the folder (sdcard/ if none is given) and, as the ROM of the
# X16 is not in the repository, one of its own that only goes round and round: enough to go through
# the settings, the screen, the ROM, the cores and the USB. QEMU does not emulate the sound, which
# comes next, and QEMU 8.2 has no Raspberry Pi 4 or 5.
#
# Needs qemu-system-aarch64 (with raspi3b), mtools, dosfstools and python3.
#
set -e
CARD="$(cd "${1:-$(dirname "$0")/../../sdcard}" && pwd)"
SECS="${SECS:-90}"                            # how long to wait
READY="Using device/interface int3-1-1"       # the USB keyboard: by then the four cores are running
T="$(mktemp -d)"
trap '[ -n "$Q" ] && kill -9 "$Q" 2>/dev/null; rm -rf "$T"' EXIT

# the ROM: 256 KB; in each bank, C000: JMP C000, and the vectors at FFFA-FFFF
python3 - "$T/rom.bin" <<'P'
import sys
bank = bytearray(16384)
bank[0:3] = b'\x4c\x00\xc0'
bank[0x3ffa:] = b'\x00\xc0' * 3
open(sys.argv[1], 'wb').write(bytes(bank) * 16)
P

# the card: 256 MB, with a partition table and one FAT32 partition at 1 MB
export MTOOLS_SKIP_CHECK=1
truncate -s 255M "$T/p"
mkfs.fat -F 32 -s 4 -n X16 "$T/p" > /dev/null
(cd "$CARD" && mcopy -s -Q -i "$T/p" ./* ::)
mmd -i "$T/p" ::/x16 2> /dev/null || true
mcopy -o -i "$T/p" "$T/rom.bin" ::/x16/rom.bin
python3 - "$T/p" "$T/sd.img" <<'P'
import struct, sys
mbr = bytearray(1048576)
mbr[446:462] = struct.pack('<8BII', 0x80, 0, 2, 0, 0x0c, 255, 255, 255, 2048, 255 * 2048)
mbr[510:512] = b'\x55\xaa'
with open(sys.argv[2], 'wb') as f:
	f.write(mbr)
	f.write(open(sys.argv[1], 'rb').read())
P

qemu-system-aarch64 -M raspi3b -kernel "$CARD/kernel8.img" -drive "file=$T/sd.img,if=sd,format=raw" \
	-usb -device usb-kbd -serial "file:$T/s0" -serial "file:$T/s1" -display none -monitor none \
	< /dev/null > "$T/qemu.log" 2>&1 &
Q=$!
disown "$Q"

log() { cat "$T/s0" "$T/s1" "$T/qemu.log" 2> /dev/null | tr -d '\r' | grep -av '^$' || true; }
bad() { log | grep -aiE 'assertion|exception|panic|cannot mount|stack overflow'; }

R="it did not finish starting in $SECS seconds"
for ((i = 0; i < SECS; i++)); do
	sleep 1
	if bad > /dev/null; then R="it stopped"; break; fi
	if ! kill -0 "$Q" 2> /dev/null; then R="QEMU ended"; break; fi
	if log | grep -aq "$READY"; then
		sleep 8                               # and it does not stop afterwards
		if bad > /dev/null; then R="it stopped after starting"; else R=""; fi
		break
	fi
done
log
[ -z "$R" ] || { echo "FAIL: $R"; exit 1; }
echo "PASS: the Pi 3 kernel starts"
