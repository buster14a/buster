#!/usr/bin/env bash
# kern.sh OUTDIR ARM SECONDS ROW...: kernel cycles of whole processes by symbol
D=/dev/shm/claude-wf0c-next; O=$D/$1; ARM=$2; S=$3; shift 3; mkdir -p $O $D/out; cd $D/out
for r in "$@"; do n=${r/:/_}; perf record -q -a -C 2 -e cycles:k -c 100003 -g -o $O/$n.data -- env COLD_NO_COUNTERS=1 ../tools/cold ../args $S 100000 2 $r $ARM=$D/bin/$ARM > $O/$n.runs 2> $O/$n.err; done
for r in "$@"; do n=${r/:/_}; perf script -i $O/$n.data -F comm,ip,sym --no-inline 2>> $O/$n.err | zstd -q -6 > $O/$n.st.zst & done; wait; rm -f $O/*.data; ls -la $O | head -30; wc -l $O/*.runs
