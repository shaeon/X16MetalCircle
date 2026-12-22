#!/bin/sh
# usage: dup_replica.sh <objcopy> <in.o> <out.o>
# Makes a second, fully independent copy of the renderer replica object by
# renaming every defined global symbol with the c1_ prefix.
set -e
OBJCOPY=$1; IN=$2; OUT=$3
NM=$(echo "$OBJCOPY" | sed 's/objcopy$/nm/')
$NM --defined-only -g "$IN" | awk '{print $3 " c1_" $3}' > "$OUT.syms"
$OBJCOPY --redefine-syms="$OUT.syms" "$IN" "$OUT"
