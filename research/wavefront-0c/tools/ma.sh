#!/usr/bin/env bash
# ma.sh BIN TAG: musl's 1,275 oracle units with BIN, then roles against the oracle
S=/tmp/claude-0/s/744440734721/scratchpad; cd $S; W=/dev/shm/pmw1.$2; rm -rf $W; mkdir -p $W; cp -r /dev/shm/ma/* $W/; mapfile -d '' -t FL < args_rel/mA.flags; mapfile -d '' -t U < args_rel/mA.units; (cd $W; $S/sde/kit/pinkit/pin -t $S/pmu/obj-intel64/pmu.so -model 1 -o $S/out/$2.mA -- $1 "${FL[@]}" "${U[@]}" 2>&1 | tail -3); rm -rf $W; python3 -I tools/roles.py base/buster-cc out/m.B $1 out/$2.mA
