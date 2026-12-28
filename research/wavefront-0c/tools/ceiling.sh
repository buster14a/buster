#!/usr/bin/env bash
# ceiling.sh OUT ROUNDS REPS: cycles of whole cold processes on CPU 2 for main and the prototype: F the batch, A the files that the oracle covers, B the same
# with only the header text that they use, H one file that reads each header of the batch once, E an empty file; and the pure I/O of the batch.
P=/dev/shm/claude-4961-proof; O=$1; W=$(mktemp -d /dev/shm/ceil.XXXXXX); cd "$W" || exit 1; : > "$O"
one() { LC_ALL=C perf stat -x, -r "$N" -e cycles:u,instructions:u,branch-misses:u,cycles:k -o st taskset -c 2 "${@:3}" > /dev/null 2> err || { echo "failed $1 $2 $(head -c 200 err)"; }; awk -F, -v v="$1" -v b="$2" '/^[0-9]/{print v, b, $3, $1, $5}' st >> "$O"; }
N=$3
for ((r = 0; r < $2; r++)); do for c in musl1336 lua33 ctest220; do for k in F A B H E; do
  mapfile -d '' -t FL < "$P/args/$c$k.flags"; mapfile -d '' -t U < "$P/args/$c$k.units"
  for b in base head; do one "$c$k" $b "$P/bin/$b" "${FL[@]}" "${U[@]}"; done
done; one "${c}F" floor "$P/bin/batchfloor" "$P/args/$c.list"; done; done
