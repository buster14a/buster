#!/usr/bin/env bash
# prof.sh OUTDIR ARM PERIOD SECONDS ROW...: samples of all cycles on CPU 2 with kernel call chains while cold runs the arm over a row, by kb.py
D=/dev/shm/claude-wf0c-next; O=$D/$1; ARM=$2; P=$3; S=$4; shift 4; mkdir -p $O $D/out; cd $D/out
for r in "$@"; do n=${r/:/_}; perf record -q -a -C 2 -e cycles -c $P -g -o $O/$n.data -- env COLD_NO_COUNTERS=1 ../tools/cold ../args $S 100000 2 $r $ARM=$D/bin/$ARM > $O/$n.runs 2> $O/$n.err; done
for r in "$@"; do n=${r/:/_}; (perf script -i $O/$n.data -F comm,ip,sym 2>> $O/$n.err | python3 -I $D/tools/kb.py $r $(wc -l < $O/$n.runs) $O/$n.txt) & done; wait; rm -f $O/*.data
