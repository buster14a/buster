#!/usr/bin/env bash
# arms.sh OUT ROUNDS REPS CORPORA ARM...: cycles, instructions and faults of whole cold batches on CPU 2, the arms in turn
P=/dev/shm/claude-4961-proof; O=$1; R=$2; N=$3; C=$4; shift 4; W=$(mktemp -d /dev/shm/arms.XXXXXX); cd "$W" || exit 1; : > "$O"
for ((r = 0; r < R; r++)); do for c in ${C//,/ }; do mapfile -d '' -t FL < "$P/args/${c}F.flags"; mapfile -d '' -t U < "$P/args/${c}F.units"
  for b in "$@"; do LC_ALL=C perf stat -x, -r "$N" -e cycles:u,cycles:k,instructions:u,page-faults,task-clock -o st taskset -c 2 "$P/bin/$b" "${FL[@]}" "${U[@]}" > /dev/null 2> err || echo "failed $c $b $(head -c 200 err)"
    awk -F, -v v="$c" -v b="$b" '/^[0-9]/{print v, b, $3, $1, $5}' st >> "$O"; done; done; done; rm -rf "$W"
