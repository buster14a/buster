#!/bin/bash
# varrev.sh REPO REV NAME: that revision with a layout of its own as bin/NAME, then at the four placements of wf_bench --sweep, in ship/bin
. /root/w.env; export W WF_SCRATCH; r=$1; v=$2; n=$3; T=/dev/shm/v.$n; rm -rf $T; mkdir -p $T; cd $r; git archive $v | tar -C $T -xf -; cd $T
export PATH=$(ls -d ~/.cache/buster/toolchain/*/llvm-23.1.4/bin):$PATH; mkdir -p build; clang -O2 -w src/buster/tools/dev/layout.c -o build/wf_layout && ./build/wf_layout --inputs $W/inputs > $W/out/layout.$n.txt 2>&1 || { tail -3 $W/out/layout.$n.txt; exit 1; }
/home/user/buster/research/wf0c-next/tools/build.sh $T $W/bin/$n cc 2>&1 | grep -E "error|ok"; cd $W; JOBS=${JOBS:-2} tools/padbuild.sh $T $n 0 1056 2112 3168; for q in 0 1056 2112 3168; do mkdir -p ship/bin/$n+$q; cp bin/$n+$q/buster-cc ship/bin/$n+$q/; done; echo "$n ready"
