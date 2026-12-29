#!/usr/bin/env bash
# fx.sh ID...: the fixture suites of a state's own wf_gates, with its drivers; and the x86-64-v3 build's syntax
CL=$(ls -d ~/.cache/buster/toolchain/*/llvm-*/bin/clang | head -1); export PATH=$(dirname $CL):$PATH
for i in "$@"; do T=~/series/$i; O=~/wf0c/bin/S.$i; R=~/series/$i.fx; cd $T; : > $R; $CL -O2 -w src/tests/compiler/gates.c -o $O/wf_gates 2>> $R || echo "gates FAILED" >> $R
 one() { s=$1; shift; a=$SECONDS; timeout 280 $O/wf_gates --fixture $s $O/buster-cc $CL "$@" > $R.$s 2>&1; echo "$s exit $? $(tail -1 $R.$s | cut -c1-110) $((SECONDS-a)) s" >> $R; }
 for s in pragma cond attributes diag required pptok sema values target outside; do one $s & while [ $(jobs -rp | wc -l) -ge 4 ]; do wait -n; done; done
 for s in errors names references tables; do one $s $O/buster-opt & while [ $(jobs -rp | wc -l) -ge 4 ]; do wait -n; done; done
 for s in batch options driver; do one $s $O/buster-wf & while [ $(jobs -rp | wc -l) -ge 4 ]; do wait -n; done; done; wait
 echo "$i: $(grep -c 'exit 0' $R) of 17 suites pass"; grep -v "exit 0" $R; done
