#!/usr/bin/env bash
# time.sh SECONDS ROWS NAME...: cold wall time against the first NAME, ten fresh copies of each build, on CPUs 1 to 3 at once (each its own rounds)
W=${WF0C:?}; S=$1; RW=$2; shift 2; T=$(cd "$(dirname "$0")/../tools" && pwd); C=/dev/shm/tc.$$; mkdir -p $C
A=(); for n in "$@"; do l=; for k in 1 2 3 4 5 6 7 8 9 10; do cat $W/bin/$n/buster-cc > $C/$n.$k; chmod +x $C/$n.$k; l+=,$C/$n.$k; done; A+=("$n=${l:1}"); done
for c in 1 2 3; do mkdir -p $C/o$c; (cd $C/o$c && COLD_NO_COUNTERS=1 $W/cold $W/args $S 100000 $c $RW "${A[@]}" 2> /dev/null > $W/out/t.$c) & done; wait; python3 -I $T/t.py $W/out/t.1 $W/out/t.2 $W/out/t.3 --base=$1; rm -rf $C
