#!/bin/bash
# itrace.sh BUILD ROW...: traces into /dev/shm/it/BUILD.ROW (small processes: each:N as cnt9.sh, one after the other)
. /root/w.env; n=$1; shift; mkdir -p /dev/shm/it; cd $W
for c in $*; do echo $c; done | xargs -P 4 -I{} python3 $W/pmu/itrace.py $n {}
