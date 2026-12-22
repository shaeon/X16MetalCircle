#!/bin/sh
# the protection of the Pi's card against a real FAT32 (needs dosfstools and mtools)
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); B=$(mktemp -d); cd "$B"
for t in mkfs.fat mcopy; do command -v $t >/dev/null || { echo "SKIP: card protection ($t missing)"; exit 0; }; done
gcc -std=gnu11 -O2 -Wall -Wextra -fsanitize=address,undefined -I$R/src $R/tests/host/test_cardguard.c $R/src/cardguard.c -o t
mkdir -p f/x16/"Carpeta con nombre largo" f/firmware f/overlays f/juegos
r() { head -c $1 /dev/urandom > "$2"; }
r 900000 f/kernel8.img; r 900000 f/kernel8-rpi4.img; r 3000000 f/start4.elf; r 5000 f/fixup4.dat; r 700 f/config.txt
r 40 f/cmdline.txt; r 50000 f/bootcode.bin; r 56000 f/bcm2711-rpi-4-b.dtb; r 400000 "f/firmware/brcmfmac43455-sdio.bin"; r 3000 "f/firmware/un nombre bastante largo para la prueba.txt"
r 1000 f/overlays/uno.dtbo; printf 'psk="secreto"' > f/wpa_supplicant.conf; r 262144 f/x16/rom.bin; head -c 4096 /dev/zero | tr '\0' c > f/x16/x16.cfg
r 16384 "f/x16/Carpeta con nombre largo/juego.nvram"; r 100000 f/juegos/libre.prg; r 100000 f/x16/libre.prg
for spc in 1 8; do
	rm -f p.img card.img
	truncate -s $((spc == 1 ? 60 : 300))M p.img; mkfs.fat -F 32 -s $spc p.img > /dev/null
	# interleaved, so that the files are in pieces and share FAT sectors
	(cd f; for x in juegos x16 firmware overlays *.*; do MTOOLS_SKIP_CHECK=1 mcopy -s -i ../p.img "$x" ::; done)
	{ head -c 1048576 /dev/zero; cat p.img; } > card.img
	python3 - <<PY
import struct,os
n=os.path.getsize('p.img')//512
f=open('card.img','r+b'); f.seek(446); f.write(struct.pack('<8BII',0x80,0,2,0,0x0c,255,255,255,2048,n)); f.seek(510); f.write(b'\x55\xaa')
PY
	./t card.img
	export MTOOLS_SKIP_CHECK=1
	(cd f; find . -type f ! -name 'libre*' ! -name 'wpa*' | while read x; do mcopy -n -i ../card.img@@1M "::${x#./}" ../out 2>../err && cmp -s ../out "$x" || { echo "FAIL: $x $(cat ../err)"; touch ../bad; }; rm -f ../out; done)
	mcopy -n -i card.img@@1M ::juegos/libre.prg out 2>/dev/null && { echo "FAIL: libre.prg should be gone"; touch bad; }
done
[ ! -e bad ] && echo "PASS: card protection"
rm -rf "$B"
