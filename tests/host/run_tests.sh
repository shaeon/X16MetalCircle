#!/bin/sh
# Host test: builds the portable core with gcc and checks (a) the disk cache,
# (b) that 1 and 2 VERA renderer replicas produce bit-identical frames.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); B=${TMPDIR:-/tmp}/x16host.$$; mkdir -p "$B"; cd "$B"
INC="-I$R/shim -I$R/x16core -I$R/x16core/cpu -I$R/src -I$R/tests/host"
for f in $R/src/idle.c $R/src/framesync.c $R/src/machine.c $R/src/render_core.c $R/src/imgcache.c $R/src/fileio.c $R/src/ieee_prg.c $R/src/uart16550.c $R/src/midicard.c $R/src/serialcard.c \
         $(ls $R/x16core/*.c | grep -v '/memory.c$') $R/tests/host/platform_host.c $R/tests/host/test_host.c; do
  gcc -std=gnu11 -O2 -w $INC -c $f -o $(basename $f .c).o
done
for f in $R/x16core/ymglue.cpp $R/x16core/ymfm/ymfm_opm.cpp; do
  g++ -O2 -w -I$R/shim -I$R/x16core -I$R/x16core/ymfm -c $f -o $(basename $f .cpp).o
done
sh $R/tools/dup_replica.sh objcopy video_render.o video_render_c1.o
g++ *.o -o test_host -lpthread -lm
./test_host cache
./test_host run 1 600 one.txt
./test_host run 2 600 two.txt
cmp one.txt two.txt && echo "PASS: 1 and 2 renderers give identical frames"

# YM2151 idle skip: silence stays silent, and a note after the idle period sounds like the reference
for v in skip ref; do
  D=""; [ $v = ref ] && D="-DYM_NOSKIP"
  g++ -O2 -w $D -I$R/shim -I$R/x16core -I$R/x16core/ymfm $R/tests/host/test_ym.cpp $R/x16core/ymglue.cpp $R/x16core/ymfm/ymfm_opm.cpp -o ym_$v
  YM_OUT=ym_$v.bin ./ym_$v
done
python3 - <<'PY'
import struct,sys
def load(n):
    d=open(n,"rb").read(); sec=struct.unpack("Q",d[:8])[0]; a=struct.unpack("%dh"%((len(d)-8)//2),d[8:]); return sec,a
s1,a=load("ym_skip.bin"); s2,b=load("ym_ref.bin")
assert s1==s2 and len(a)==len(b)
# 1. everything before the second note is bit-identical (including the silent stretch)
if a[:s1]!=b[:s1]: print("FAIL: output differs before the second note"); sys.exit(1)
# 2. the silent stretch really is silent
tail=a[s1-2*40000:s1]
if any(tail): print("FAIL: not silent while idle"); sys.exit(1)
# 3. the second note matches the reference closely (the chip's free-running counters were paused)
peak=max(abs(x) for x in b[s1:]); diff=max(abs(x-y) for x,y in zip(a[s1:],b[s1:]))
print("YM idle skip: peak %d, max difference after idle %d (%.2f%%)"%(peak,diff,100.0*diff/peak))
sys.exit(0 if peak>1000 and diff<=0.05*peak else 1)
PY
echo "PASS: YM idle skip"

# HDMI AVI InfoFrame patcher against a simulated register file (VIC 1, aspect bits, checksum, refusals)
g++ -O1 -w -I$R/tests/host/stubs -I$R/src $R/tests/host/test_avi.cpp $R/src/hdmi_aspect.cpp -o avi_test
./avi_test

# the fast path of the 65C02 against the ordinary one
gcc -std=gnu11 -O1 -w -I$R/shim -I$R/x16core -I$R/x16core/cpu -I$R/src -c $R/tests/host/test_cpu.c -o cpu1.o
gcc -w -c $R/tests/host/test_cpu_stubs.c -o cpu2.o && gcc cpu1.o cpu2.o -o cpu_test
./cpu_test 8000 | grep -a "^PASS\|^FAIL\|^run" | tee cpu.log; grep -q ^PASS cpu.log

# how a held key repeats: the keyboard command of the KERNAL, through the I2C bus
gcc -std=gnu11 -O1 -w $INC -c $R/tests/host/test_keys.c -o keys_main.obj
g++ $(ls *.o | grep -v '^test_host.o$\|^cpu[12].o$') keys_main.obj -o keys_test -lpthread -lm
./keys_test > keys.log || { grep FAIL keys.log; exit 1; }
echo "PASS: keyboard repeat ($(grep -c ^PASS keys.log) checks)"

# clock governor
gcc -std=gnu11 -O1 -Wall -I$R/src $R/tests/host/test_governor.c $R/src/governor.c -o gov_test
./gov_test && echo "PASS: clock governor"

# one frame per refresh of the display
gcc -std=gnu11 -O1 -Wall -I$R/src $R/tests/host/test_framesync.c $R/src/framesync.c -o sync_test
./sync_test && echo "PASS: display synchronisation"

# the Pi card as the disk of the X16
sh $R/tests/host/test_cardguard.sh

# the UARTs of the expansion cards
gcc -std=gnu11 -O1 -Wall -Wextra -fsanitize=address,undefined -I$R/src $R/tests/host/test_uart.c $R/src/uart16550.c -o uart_test
./uart_test && echo "PASS: UART 16550"

# installing an update from the package of a release
g++ -std=c++17 -O1 -w -fsanitize=address,undefined -I$R/tests/host/stubs -I$R/src/update $R/tests/host/test_update.cpp $R/src/update/updater.cpp $R/src/update/zipfile.cpp $R/src/update/inflate.cpp -o update_test
./update_test > update.log || { grep FALLO update.log; exit 1; }
echo "PASS: updates ($(grep -c ^ok update.log) checks)"
