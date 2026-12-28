#!/usr/bin/env bash
# single.sh OUT STAGES: the single files' costs on CPU 2: whole cold processes of pinned main (F the file, B its oracle, floor the files' I/O alone), and main's
# own counters by stage (buster-wf --perf-stages, warm, five passes)
P=/dev/shm/claude-4961-proof; O=$1; G=$2; W=$(mktemp -d /dev/shm/single.XXXXXX); : > "$O"; : > "$G"
one() { LC_ALL=C perf stat -x, -r 8 -e cycles:u,instructions:u,branch-misses:u,cycles:k -o "$W/st" taskset -c 2 "${@:3}" > /dev/null 2> "$W/err" || echo "failed $1 $2 $(head -c 200 "$W/err")"; awk -F, -v v="$1" -v b="$2" '/^[0-9]/{print v, b, $3, $1, $5}' "$W/st" >> "$O"; }
for ((r = 0; r < 3; r++)); do for c in sqlite3 shell radbin lnk raddbg; do for k in F B; do [ -f "$P/args/$c$k.flags" ] || continue
  mapfile -d '' -t FL < "$P/args/$c$k.flags"; mapfile -d '' -t U < "$P/args/$c$k.units"; D=$(cat "$P/args/$c$k.cwd"); cd "${D:-$W}" || exit 1
  for b in base new; do one "$c$k" $b "$P/bin/$b" "${FL[@]}" "${U[@]}" -o "$W/o.o"; done; done
  cd "$W" && one "${c}F" floor "$P/bin/batchfloor" "$P/args/$c.list"; done; done
for c in sqlite3 shell radbin lnk raddbg; do mapfile -d '' -t FL < "$P/args/${c}F.flags"; mapfile -d '' -t U < "$P/args/${c}F.units"; D=$(cat "$P/args/${c}F.cwd"); cd "${D:-$W}" || exit 1
  X=(); for f in "${FL[@]}"; do case $f in -c|-w|-O0|-mcx16) ;; *) X+=("$f");; esac; done
  echo "== $c" >> "$G"; taskset -c 2 "$P/bin/wf" --perf-stages 5 "${U[0]}" "$W/o.o" "${X[@]}" >> "$G" 2>&1; done
rm -rf "$W"
