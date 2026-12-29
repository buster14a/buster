#!/usr/bin/env bash
# stall.sh OUT ROWS ARM...: per row and arm, the events of three sets, medians of a few rounds
D=/dev/shm/claude-wf0c-next; O=$D/res/$1.txt; R=$2; shift 2; cd $D/out; : > $O; A=(); for a in "$@"; do A+=("$a=$D/bin/$a"); done
for s in "empty,notdone,load,misp=d6:1,d6:2,d6:a2,c3:0" "icl2,icsys,dl2,dl3=82:0,83:0,43:1,43:e" "nofront,backend,ops,resync=1a0:1,1a0:1e,c1:0,96:0" ; do n=${s%%=*}; echo "SET $n" >> $O; COLD_EVENTS=${s#*=} ../tools/cold2 ../args 9 200 2 $R "${A[@]}" >> $O 2>> $O.err; done
