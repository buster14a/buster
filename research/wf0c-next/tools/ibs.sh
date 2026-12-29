#!/bin/bash
# ibs.sh OUTDIR BIN SECONDS CORPUS...: instruction-based samples of micro-ops (op.*) and of fetches (fetch.*), as tools/ibsx writes them.
# Each recording goes to the same file, which the next one overwrites.
D=/dev/shm/claude-wf0c-next; o=$D/$1; b=$2; n=$3; shift 3; mkdir -p $o; cd $D/out; export COLD_NO_COUNTERS=1; T=$D/prof/ibs.data
for c in "$@"; do f=${c//:/_}
 perf record -q -e ibs_op/cnt_ctl=1,swfilt=1/u -c 200000 --raw-samples -o $T -- $D/tools/cold $D/args $n 100000 2 $c B=$D/bin/$b > /dev/null 2> $o/op.$f.err; $D/tools/ibsx op $T > $o/op.$f.bin 2>> $o/x.log
 perf record -q -e ibs_fetch/rand_en=1,swfilt=1/u -c 160000 --raw-samples -o $T -- $D/tools/cold $D/args $n 100000 2 $c B=$D/bin/$b > /dev/null 2> $o/fetch.$f.err; $D/tools/ibsx fetch $T > $o/fetch.$f.bin 2>> $o/x.log
done
cat $o/x.log; cat $o/*.err | head -5; ls -la $o
