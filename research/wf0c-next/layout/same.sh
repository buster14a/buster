#!/usr/bin/env bash
# same.sh BASE NAME...: lines of the comparisons of objects, messages and exit codes, in batches and one process a file, that differ; and how many were level
T=$(cd "$(dirname "$0")/../tools" && pwd); B=$WF0C/bin/$1/buster-cc; shift; for n in "$@"; do { python3 -I $T/ocmp.py $B $WF0C/bin/$n/buster-cc ctest220 lua33 musl1336 sqlite3 shell raddbg radbin lnk; python3 -I $T/ocmp.py --units $B $WF0C/bin/$n/buster-cc ctest220 lua33 musl1336; } 2>&1 | awk -v n=$n '/differ 0 \[\] missing \[\] messages same/{k++; next} {print n": "$0} END{print n": "k" of 11 level"}'; done
