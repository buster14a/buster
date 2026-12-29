#!/bin/bash
# chk.sh NAME: objects, messages and exit codes against B on all corpora, batches and one process a file
. /root/w.env; B=$W/bin/${BASE:-mn2}/buster-cc; N=$W/bin/$1/buster-cc
(python3 tools/ocmp.py $B $N raddbg lnk 2>&1 | tail -2) & (python3 tools/ocmp.py $B $N sqlite3 shell radbin ctest220 lua33 musl1336 2>&1 | tail -6) & (python3 tools/ocmp.py --units $B $N lua33 ctest220 2>&1 | tail -2) & (python3 tools/ocmp.py --units $B $N musl1336 2>&1 | tail -1) & wait
