#!/usr/bin/env bash
# mkdbg.sh OUT: the current tree with tracing of header text (lex:), missed recordings (miss:) and aborted ones (abort:) under --preamble-trace
S=/tmp/claude-0/s/744440734721/scratchpad; rm -rf $S/dbg/src; cp -r /home/user/buster/src $S/dbg/; cd $S/dbg; python3 $S/tools/dbgpatch.py && $S/tools/mkcc.sh $S/dbg $1
