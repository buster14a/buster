#!/usr/bin/env bash
# smaps.sh ARM CORPUS N...: the memory of single compiles at their exit, for the Nth files of a corpus
D=/dev/shm/claude-wf0c-next; ARM=$1; C=$2; shift 2; mkdir -p $D/out; cd $D/out; [ -x ../tools/smaps ] || gcc -O2 -w ../tools/smaps.c -o ../tools/smaps
mapfile -d '' F < ../args/$C.flags; mapfile -d '' U < ../args/$C.units; W=$(cat ../args/$C.cwd); [ -n "$W" ] && cd "$W"
for n in "$@"; do echo "== ${U[$n]##*/}"; $D/tools/smaps $D/bin/$ARM "${F[@]}" "${U[$n]}" -o $D/out/sm.o; done
