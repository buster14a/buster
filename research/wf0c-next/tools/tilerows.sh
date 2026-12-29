#!/usr/bin/env bash
# tilerows.sh: rows that compile a corpus with another tile size, next to the ordinary ones in args
cd /dev/shm/claude-wf0c-next/args
for c in sqlite3 shell raddbg radbin lua33; do for t in 24576 32768 65536 98304; do k=${c}t$((t/1024)); { printf -- '--tile-target\0%s\0' $t; cat $c.flags; } > $k.flags; cp $c.units $k.units; cp $c.cwd $k.cwd; done; done; ls | grep -c 't[0-9][0-9]*\.flags'
