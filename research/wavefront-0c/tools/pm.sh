#!/usr/bin/env bash
# pm.sh BIN TAG CORPUS...: software PMU over a corpus in one batch; the profile goes to out/TAG.CORPUS. musl runs with short names, for Pin's argument limit.
S=/tmp/claude-0/s/744440734721/scratchpad
B=$1; T=$2; shift 2
one() {
  local c=$1
  if [ "$c" = musl1336 ]; then
    rm -f $S/out/$T.$c; local W=/dev/shm/pmw.$T.$c; rm -rf $W; mkdir -p $W; cp -r /dev/shm/ma/* $W/
    mapfile -d '' -t FL < $S/args_rel/mF.flags; mapfile -d '' -t U < $S/args_rel/mF.units
    (cd $W && $S/sde/kit/pinkit/pin -t $S/pmu/obj-intel64/pmu.so -model 1 -o $S/out/$T.$c -- $B ${BIN_FLAGS:-} "${FL[@]}" "${U[@]}" 2>&1 | tail -c 600); rm -rf $W
  else
    python3 -I $S/tools/spmu.py run $B $c $S/out/$T.$c batch
  fi
}
for c in "$@"; do one $c & done; wait
for c in "$@"; do echo "== $c"; if [ -f $S/out/base.$c ]; then python3 -I $S/tools/spmu.py diff $S/base/buster-cc $S/out/base.$c $B $S/out/$T.$c 0; else python3 -I $S/tools/spmu.py sum $B $S/out/$T.$c 0; fi; done
