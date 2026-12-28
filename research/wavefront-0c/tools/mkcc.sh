#!/usr/bin/env bash
# mkcc.sh TREE OUT: the production buster-cc of a source tree.
set -e
CL=/root/.cache/buster/toolchain/4444af0bee44de2d/llvm-23.1.4/bin/clang
cd "$1"
mapfile -d '' -t zen5 < <(BUSTER_HOST_ARCH=znver5 ./build.sh print-host-flags)
F=$(sed -n 's/^buster-cc compile //p' src/buster/app/drivers.flags); L=$(sed -n 's/^buster-cc link //p' src/buster/app/drivers.flags)
exec $CL "${zen5[@]}" $F ${EXTRA:-} -Isrc src/buster/app/cc.c -o "$2" $L
