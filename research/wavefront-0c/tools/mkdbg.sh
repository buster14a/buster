#!/usr/bin/env bash
# mkdbg.sh OUT: the current tree with tracing of header text (lex:), missed recordings (miss:) and aborted ones (abort:) under --preamble-trace
S=${WF_SCRATCH:?the work directory}; rm -rf $S/dbg/src; cp -r ${WF_TREE:?the checkout}/src $S/dbg/; cd $S/dbg; python3 $S/tools/dbgpatch.py && $S/tools/mkcc.sh $S/dbg $1
