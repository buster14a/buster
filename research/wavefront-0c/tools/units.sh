#!/usr/bin/env bash
# units.sh BIN TAG CORPUS: instructions of each unit of a batch, to out/units.TAG.CORPUS
S=/tmp/claude-0/s/744440734721/scratchpad; B=$1; T=$2; c=$3; A=${SPMU_ARGS:-$S/args}
mapfile -d '' -t FL < $A/$c.flags; mapfile -d '' -t U < $A/$c.units; W=/dev/shm/un.$T.$c; rm -rf $W; mkdir -p $W
if [ $c = musl1336 ]; then mapfile -d '' -t FL < $S/args_rel/mF.flags; mapfile -d '' -t U < $S/args_rel/mF.units; cp -r /dev/shm/ma/* $W/; fi
(cd $W; $S/sde/kit/pinkit/pin -t $S/pmu/obj-intel64/units.so -o $S/out/units.$T.$c -- $B "${FL[@]}" "${U[@]}" 2>&1 | tail -3); rm -rf $W
