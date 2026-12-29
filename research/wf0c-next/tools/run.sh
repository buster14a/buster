#!/usr/bin/env bash
# run.sh COMMAND...: compare a build with B. WF0C is setup.sh's directory; a build NAME is $WF0C/bin/NAME/buster-cc (build.sh TREE $WF0C/bin/NAME).
T=$(cd "$(dirname "$(readlink -f "$0")")" && pwd); : "${WF0C:?setup.sh prints it}"; ALL="ctest220 lua33 musl1336 sqlite3 shell raddbg radbin lnk"; c=${1:-help}; shift
b() { echo "$WF0C/bin/$1/buster-cc"; }
case $c in
objects) N=$1; shift; python3 -I "$T/ocmp.py" "$(b B)" "$(b $N)" ${*:-$ALL} ;;                       # batches: objects, messages and exit codes against B
units) N=$1; shift; python3 -I "$T/ocmp.py" --units "$(b B)" "$(b $N)" ${*:-ctest220 lua33 musl1336} ;; # the same, one process a file
count) N=$1; k=$2; m=${3:-batch}; o=$WF0C/out/$N.$k.${m%%:*}; [ $k$m = musl1336batch ] && { echo "musl's batch is over Pin's argument limit: use each:24"; exit 1; }
  python3 -I "$T/spmu.py" run "$(b $N)" $k $o $m && python3 -I "$T/spmu.py" sum "$(b $N)" $o ${TOP:-25} ;; # exact instructions, modelled mispredicts and caches; mode each:N compiles N files, a process each
diff) N=$1; k=$2; m=${3:-batch}; python3 -I "$T/spmu.py" diff "$(b B)" $WF0C/out/B.$k.$m "$(b $N)" $WF0C/out/$N.$k.$m ${TOP:-20} ;;
calls) N=$1; k=$2; shift 2; python3 -I "$T/calls.py" "$(b $N)" $WF0C/out/$N.$k.batch "$@" ;;
top) WF_SCRATCH=$WF0C python3 -I "$T/top.py" $1 $2.${4:-batch} ${3:-60} ;;
cats) N=$1; shift; WF_SCRATCH=$WF0C python3 -I "$T/cats.py" $N "$@" ;;
fd) WF_SCRATCH=$WF0C python3 -I "$T/fd.py" $1 $2 $3 ${4:-30} ;;
funcs) N=$1; R=$2; shift 2; O=(); for k in "$@"; do O+=("$WF0C/out/$N.$k.batch"); done; python3 -I "$T/funcs.py" "$(b $N)" "$R" "${O[@]}" ;;
misses) N=$1; k=$2; python3 -I "$T/missline.py" "$(b $N)" "$(b $N)" $WF0C/out/$N.$k.batch "${3:-40}" ${4:+"$4"} ;; # needs a build with BUSTER_DEBUG_INFO=1
stages) N=$1; k=$2; m=${3:-batch}; python3 -I "$T/stages.py" "$(b $N)" $WF0C/out/$N.$k.$m 1000000 ;;
time) R=$1; S=$2; shift 2; A=(); for n in "$@"; do A+=("$n=$(b $n)"); done; mkdir -p /dev/shm/wf0c.o; cd /dev/shm/wf0c.o && "$WF0C/cold" "$WF0C/args" $S 1000 1 $R "${A[@]}" 2> /dev/null > "$WF0C/out/time.txt"; python3 -I "$T/t.py" "$WF0C/out/time.txt" --base=$1 ;; # cold wall time in this container: rows, seconds, builds; only changes of 2% and more mean anything here
pages) N=$1; shift; python3 -I "$T/touch.py" "$(b $N)" "$@" ;;                                       # the 4 KiB pages that one compile touches
*) cat <<'X'
objects NAME [CORPUS...]        a batch each: objects, messages and exit codes against B's (all eight corpora by default)
units NAME [CORPUS...]          the same, one process a file (ctest220 lua33 musl1336)
count NAME CORPUS [each:N]      exact instructions, and modelled mispredictions, caches and cycles, by function; each:N compiles N files, a process each
diff NAME CORPUS [each:N]       what changed against B by function (count B first for each:N); TOP=60 for more lines
calls NAME CORPUS [PATTERN...]  how often functions are entered, instructions and mispredictions a call
stages NAME CORPUS [each:N]     the same counts by stage
top NAME CORPUS [N] [each]      the N functions with the most cycles, at 0.19 an instruction and 43 a misprediction (fits the 9700X)
cats NAME ROW...                those cycles by kind of work; a ROW is shell.batch or lua33.each
fd OLD NEW ROW [N]              what changed between two counted builds by function, at those prices
funcs NAME REGEX CORPUS...      a table: each function's share, calls, instructions and mispredictions a call, for several corpora
misses NAME CORPUS [N] [REGEX]  the source lines whose branches mispredict most; NAME must be built with debug information
time ROWS SECONDS NAME...       cold wall time here: ROWS like shell,ctest220:4 (each 4th file, a process each); NAMEs like B new. Only 2% and more mean anything
pages NAME ARGS...              the 4 KiB pages that one compile touches
X
;;
esac
