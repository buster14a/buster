#!/bin/bash
# lay.sh TREE NAME: TREE's own cc.layout and cc.order made new in the tree, then bin/NAME and bin/NAMEg built with them
cd $1 || exit 1; export WF0C=/root/wf0c WF_SCRATCH=/root/wf0c; T=/home/user/buster/research/wf0c-next/tools; TC=$(dirname $(ls -d /root/.cache/buster/toolchain/*/llvm-*/bin/clang | head -1))
[ -x /root/wf0c/gates/wf_layout ] || clang -O2 -w src/buster/tools/dev/layout.c -o /root/wf0c/gates/wf_layout
/root/wf0c/gates/wf_layout --clang $TC --inputs /root/wf0c/inputs 2>&1 | tail -4; git diff --stat | tail -3
LINES_KEPT=1 EXTRA=-gline-tables-only $T/build.sh $1 $WF0C/bin/$2g && mkdir -p $WF0C/bin/$2 && cp $WF0C/bin/$2g/buster-cc $WF0C/bin/$2/ && rm -f $WF0C/out/$2.lines.pkl
