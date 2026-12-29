#!/usr/bin/env bash
# edges.sh NAME: exact edge counts of bin/NAME/buster-cc over the training inputs, by Pin, in $WF0C/edges/NAME.*; what bolt.sh trains on
W=${WF0C:?setup.sh}; N=$1; mkdir -p $W/edges; cd $W; P="$W/sde/pinkit/pin -t $W/pin/obj-intel64/edges.so"
run() { local c=$1 k=$2 o=$W/edges/$N.$1.$2; rm -f $o; mapfile -d '' -t FL < args/$c.flags; mapfile -d '' -t U < args/$c.units; local d=$(cat args/$c.cwd); [ -n "$d" ] || d=/dev/shm/edges.$N.$c.$k; mkdir -p $d; cd $d
  if [ $k = batch ]; then $P -o $o -- $W/bin/$N/buster-cc "${FL[@]}" "${U[@]}" > /dev/null 2>&1; else for ((i = 3; i < ${#U[@]}; i += k)); do $P -o $o -- $W/bin/$N/buster-cc "${FL[@]}" "${U[i]}" > /dev/null 2>&1; done; fi; cd $W; }
run ctest220 16 & run musl1336 90 & run lua33 5 & run lua33 batch & wait; run ctest220 batch & run shell batch & run radbin batch & wait; ls -la $W/edges/$N.*
