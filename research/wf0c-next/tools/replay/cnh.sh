#!/bin/bash
# cnh.sh NAME [rows]: counts with four hashed instruction caches, over the five units (out/NAME.ROW.h)
export WF0C=/root/wf0c WF_SCRATCH=/root/wf0c PMU=pmuh; n=$1; shift; L=${*:-raddbg lnk sqlite3 radbin shell}
run(){ python3 -I /root/wf0c/sim/spmuh.py run $WF0C/bin/$n/buster-cc $1 $WF0C/out/$n.$1.h batch; }; export -f run; export n
printf '%s\n' $L | xargs -P 4 -I{} bash -c 'run {}'
