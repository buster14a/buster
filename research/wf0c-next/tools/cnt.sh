#!/bin/bash
# cnt.sh NAME [corpora...]: count NAME on the singles and one-process rows, four at a time, and compare with B
. /root/w.env; n=$1; shift; N=$W/bin/$n/buster-cc
L=${*:-shell sqlite3 radbin lnk lua33:12 musl1336:24 ctest220:44}
run() { c=${1%%:*}; if [ "$1" != "$c" ]; then sp run $N $c $W/out/$n.1.$c each:${1#*:}; else sp run $N $c $W/out/$n.$c; fi; }
export -f run sp; export N n W WF_SCRATCH BN
printf '%s\n' $L | xargs -P 4 -I{} bash -c 'run {}'
for l in $L; do c=${l%%:*}; if [ "$l" != "$c" ]; then b=out/$BN.1.$c; x=$W/out/$n.1.$c; else b=out/$BN.$c; x=$W/out/$n.$c; fi
 echo "$l $(sp diff $B $b $N $x 0 | tail -1) $(sp sum $N $x 0 | sed 's/.*model/model/')"; done
