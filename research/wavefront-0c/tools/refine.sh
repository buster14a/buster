#!/bin/bash
# Rebuild an oracle object and put back every body whose absence loses a function; repeat until the symbols agree.
S=${WF_SCRATCH:?the work directory}; c=$1
mapfile -d '' -t FL < $S/args_o/$c.flags; mapfile -d '' -t U < $S/args_o/$c.units
cd $S/orc/$c/rad/build; $S/base/buster-cc "${FL[@]}" "${U[@]}" -o /dev/shm/orc.$c.o || exit 1
nm /dev/shm/orc.$c.o | awk '$2~/[tT]/{print $3}' | sort -u > $S/out/$c.f1; nm $S/orc/$c.o | awk '$2~/[tT]/{print $3}' | sort -u > $S/out/$c.f0
echo "$c base $(wc -l < $S/out/$c.f0) oracle $(wc -l < $S/out/$c.f1) missing $(comm -23 $S/out/$c.f0 $S/out/$c.f1 | wc -l) sizes $(stat -c%s $S/orc/$c.o /dev/shm/orc.$c.o | tr '\n' ' ')"; comm -23 $S/out/$c.f0 $S/out/$c.f1 | head -12 | tr '\n' ' '; echo
