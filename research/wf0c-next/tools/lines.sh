#!/usr/bin/env bash
# lines.sh OUTDIR ARM PERIOD SECONDS ROW...: user cycles of ARM by address while cold runs it over each row on CPU 2: "count address" lines for rl.py
D=/dev/shm/claude-wf0c-next; O=$D/$1; ARM=$2; P=$3; S=$4; shift 4; mkdir -p $O $D/out; cd $D/out
for r in "$@"; do n=${r/:/_}; perf record -q -a -C 2 -e cycles:u -c $P -o $O/$n.data -- env COLD_NO_COUNTERS=1 ../tools/cold ../args $S 100000 2 $r $ARM=$D/bin/$ARM > $O/$n.runs 2> $O/$n.err; done
for r in "$@"; do n=${r/:/_}; (perf script -i $O/$n.data -F comm,ip 2>> $O/$n.err | grep -v "^ *\(cold\|perf\|env\|swapper\)" | awk '{c[$NF]++} END {for (a in c) print c[a], a}' > $O/$n.ip) & done; wait; rm -f $O/*.data; wc -l $O/*.ip
