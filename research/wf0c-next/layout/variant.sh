#!/usr/bin/env bash
# variant.sh NAME COMPILE_FLAGS [LINK_FLAGS]: buster-cc of TREE (B's by default) with more flags, as bin/NAME
W=${WF0C:?}; T=${TREE:-$W/tree.B}; N=$1; CL=$(ls -d ~/.cache/buster/toolchain/*/llvm-*/bin/clang | head -1); export PATH=$(dirname $CL):$PATH; cd $T; mkdir -p $W/bin/$N
mapfile -d '' -t H < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags 2>/dev/null)
X=src/buster/app/drivers.flags; SRC=src/buster/app/cc.c; K=buster-cc; [ -f $X ] || { X=tools/wavefront/drivers.flags; SRC=tools/wavefront/wf_cc.c; K=buster-wf-cc; }
F=$(sed -n "s/^$K compile //p" $X); L=$(sed -n "s/^$K link //p" $X); [ -z "$DROP" ] || F=${F//$DROP/}
s=$(date +%s.%N); $CL "${H[@]}" $F $2 -Isrc $SRC -o $W/bin/$N/buster-cc $L $3 2> $W/bin/$N/err && echo "$N ok $(echo "$(date +%s.%N)-$s"|bc) s" || { echo "$N FAILED"; head -${LINES_MAX:-12} $W/bin/$N/err; }
