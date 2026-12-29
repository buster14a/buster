#!/bin/bash
# variant.sh NAME [PATCH...]: the checkout's HEAD with patches (or the file edits that a script on stdin makes), its own layout, built as bin/NAME
. /root/w.env; n=$1; shift; T=/dev/shm/v.$n; rm -rf $T; mkdir -p $T; cd /home/user/buster; git archive ${REV:-HEAD} | tar -C $T -xf -; cd $T; for p in "$@"; do patch -s -p1 < $p || exit 1; done
[ -n "$EDIT" ] && { python3 -c "$EDIT" || exit 1; }
export PATH=$(ls -d ~/.cache/buster/toolchain/*/llvm-23.1.4/bin):$PATH; mkdir -p build; clang -O2 -w src/buster/tools/dev/layout.c -o build/wf_layout && ./build/wf_layout --inputs $W/inputs > $W/out/layout.$n.txt 2>&1 || { tail -3 $W/out/layout.$n.txt; exit 1; }
/home/user/buster/research/wf0c-next/tools/build.sh $T $W/bin/$n cc 2>&1 | grep -E "error|ok"
