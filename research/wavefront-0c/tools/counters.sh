#!/usr/bin/env bash
# counters.sh ARGDIR OUT REPS CORPORA LABEL=BIN...: Zen 5's counters for whole cold batches, at most four events a pass, so that nothing is multiplexed. One
# process a corpus on CPU 2, the builds in turn. On the 9700X it runs under exclusive.sh, in one short hold.
set -u
A=$1; O=$2; N=$3; C=$4; shift 4
G=("cycles:u,instructions:u,branch-misses:u,L1-icache-load-misses:u" "cycles:k,instructions:k,page-faults,task-clock"
   "r20000048f:u,r1000001a0:u,r100001ea0:u,rc1:u" "L1-dcache-load-misses:u,dTLB-load-misses:u,r0864:u,r0164:u")
W=/dev/shm/counters.$$; mkdir -p "$W"; : > "$O"
for c in ${C//,/ }; do
  mapfile -d '' -t FL < "$A/$c.flags"; mapfile -d '' -t U < "$A/$c.units"; D=$(cat "$A/$c.cwd" 2>/dev/null); X=(); [ -n "$D" ] && X=(-o "$W/out.o")
  for g in "${G[@]}"; do for r in 1 2; do for b in "$@"; do
    (cd "${D:-$W}" && LC_ALL=C perf stat -x, -r "$N" -e "$g" -o "$W/st" taskset -c 2 "${b#*=}" "${FL[@]}" "${U[@]}" "${X[@]}" >/dev/null 2>"$W/err") || { echo "failed: $c ${b%%=*}"; head -c 300 "$W/err"; }
    awk -F, -v c="$c" -v b="${b%%=*}" -v r="$r" '/^[0-9]/{print c, b, r, $3, $1, $4, $(NF>6?6:5)}' "$W/st" >> "$O"
  done; done; done
done
rm -rf "$W"
