#!/usr/bin/env bash
# pmr.sh BIN TAG NAME...: software PMU over argument lists of args_rel (musl with short names)
S=${WF_SCRATCH:?the work directory}; B=$1; T=$2; shift 2
one() { local c=$1; local W=/dev/shm/pmw.$T.$c; rm -rf $W $S/out/$T.$c; mkdir -p $W; cp -r /dev/shm/ma/* $W/; mapfile -d '' -t FL < $S/args_rel/$c.flags; mapfile -d '' -t U < $S/args_rel/$c.units; (cd $W && $S/sde/kit/pinkit/pin -t $S/pmu/obj-intel64/pmu.so -model 1 -o $S/out/$T.$c -- $B "${FL[@]}" "${U[@]}" 2>&1 | tail -c 600); rm -rf $W; }
for c in "$@"; do one $c & done; wait
