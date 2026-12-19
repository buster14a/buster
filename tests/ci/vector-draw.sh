#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# tools/ci/vector-draw.sh's collector, candidates, product waits and verdict (#2033, #2032) against separate fake
# artifact and REST services: an assignment by rank, early when
# enough qualified and late when every candidate decided or ended; a later draw's missing items; a pool of four
# configurations, the costliest items first; a candidate that takes its item and its configuration's settings, one
# ranked out, one that doesn't qualify; a rerun of the failed jobs, whose holder retakes its item or fails on a CPU that
# doesn't qualify; an item that waits for its configuration's product, from the attempt its builder last ran in, and
# fails when the builder ended without one, when no candidate can build it, or on two; and the verdict's passes, its
# incomplete and failed items, its products and its reruns. The REST fake charges each page and emits quota headers;
# artifact polling must never reach REST. Request bounds, reserve handling and complete snapshots cover #2309. No network.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
checks=0
fail() { printf 'vector-draw fixture: %s\n' "$*" >&2; exit 1; }
pass() { checks=$((checks + 1)); }
command -v jq > /dev/null || fail 'jq is required'

# The clock/error contract runs on baseline x86-64 too: the CI glue job need not have the vector target's ISA.
cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 "$root/tests/ci/vector-probe.c" -o "$work/vector-probe-fixture"
"$work/vector-probe-fixture" || fail 'the deterministic speed-probe checks'
pass

# The row's items as hosted-correctness.yml lists them, the costliest first; a pull request's row is `none` alone.
every='m1 m2 m3 m4 a1 a2 a3 a4 t1 t2 t3 t4 n1 n2 n3 n4'
export LC_ALL=C GITHUB_REPOSITORY=buster14a/buster GITHUB_RUN_ID=7 BUSTER_VECTOR_CONFIGURATIONS=none BUSTER_SANITIZER_OPTIMIZATION=3
export BUSTER_VECTOR_ITEMS="$every" VECTOR_DRAW_POLL=0 VECTOR_DRAW_COLLECT_LIMIT=2 VECTOR_DRAW_TAKE_LIMIT=2 VECTOR_DRAW_PRODUCT_LIMIT=2 VECTOR_DRAW_PRODUCT_POLL=0 VECTOR_DRAW_SERVED_POLL=0 VECTOR_DRAW_SERVED_LIMIT=2 GH_TOKEN=fixture
export RUNNER_TEMP="$work/runner" FIXTURE="$work/api"
mkdir -p "$RUNNER_TEMP" "$FIXTURE" "$work/bin"
: > "$FIXTURE/rest-calls"
printf '0\n' > "$FIXTURE/artifact-calls"
printf '0\n' > "$FIXTURE/find-calls"
p=vector-O3
products=vector-product-O3
sha=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
other=fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210

# gh api --include -H ... PATH: a charged response with quota headers. Jobs are explicitly paginated, and the
# artifacts endpoint is forbidden even if the other service fails. Every process appends to the same request log.
cat > "$work/bin/gh" <<'GH'
#!/usr/bin/env bash
set -euo pipefail
path='' included=0
while [ $# -gt 0 ]; do
    case "$1" in
        api) shift ;;
        --include) included=1; shift ;;
        --paginate|--jq) echo 'fake gh: unaccounted pagination/filtering' >&2; exit 1 ;;
        -H) shift 2 ;;
        *) path=$1; shift ;;
    esac
done
[ "$included" -eq 1 ] || { echo 'fake gh: quota headers were not requested' >&2; exit 1; }
printf '%s\n' "$path" >> "$FIXTURE/rest-calls"
count=$(wc -l < "$FIXTURE/rest-calls")
status=${FIXTURE_HTTP_STATUS:-200}
page=0
case "$path" in
    */artifacts*) echo 'fake gh: REST artifact polling is forbidden' >&2; exit 1 ;;
    */attempts/*/jobs\?per_page=100\&page=*)
        attempt=${path#*/attempts/}
        file="$FIXTURE/jobs-${attempt%%/*}.json"
        page=${path##*&page=}
        [[ "$page" =~ ^[1-9][0-9]*$ ]] || exit 1
        [ "${FIXTURE_FAIL_PAGE:-0}" -ne "$page" ] || status=503
        ;;
    */attempts/[0-9]*) file='' ;;
    *) echo "fake gh: unexpected $path" >&2; exit 1 ;;
esac
printf 'HTTP/2.0 %s Fixture\r\n' "$status"
if [ "${FIXTURE_OMIT_HEADERS:-0}" -eq 0 ]; then
    printf 'X-RateLimit-Remaining: %s\r\nX-RateLimit-Reset: %s\r\n' "${FIXTURE_REMAINING:-$((900 - count))}" "${FIXTURE_RESET:-4102444800}"
fi
printf '\r\n'
if [ "$status" -ne 200 ]; then printf '{"message":"fixture REST failure"}\n'; exit 1; fi
if [ "$page" -eq 0 ]; then
    printf '{"run_started_at":"2026-11-11T15:31:37Z"}\n'
else
    [ -e "$file" ] || { echo "fake gh: no $file" >&2; exit 1; }
    jq --argjson start "$(((page - 1) * 100))" '{total_count: (.jobs | length), jobs: .jobs[$start:($start + 100)]}' "$file"
fi
GH
chmod +x "$work/bin/gh"
export PATH="$work/bin:$PATH"

cat > "$work/bin/artifacts" <<'ARTIFACTS'
#!/usr/bin/env bash
set -euo pipefail
# find NAME: download-artifact's lookup, which serves a listed artifact only after its first FIXTURE_FIND_MISSES
# lookups (#3301), and fails every lookup with FIXTURE_FIND_FAIL=1.
if [ "$#" -eq 2 ] && [ "$1" = find ]; then
    count=$(($(cat "$FIXTURE/find-calls") + 1))
    printf '%s\n' "$count" > "$FIXTURE/find-calls"
    [ "${FIXTURE_FIND_FAIL:-0}" -eq 0 ] || { echo 'fixture Results lookup unavailable' >&2; exit 1; }
    [ "$count" -gt "${FIXTURE_FIND_MISSES:-0}" ] || exit 0
    { jq -r '.artifacts[].name' "$FIXTURE/artifacts.json"
      if [ -n "${FIXTURE_PRODUCT_AFTER_JOBS:-}" ] && grep -q '/jobs?' "$FIXTURE/rest-calls"; then
          printf '%s\n' "$FIXTURE_PRODUCT_AFTER_JOBS"
      fi; } | grep -Fx -- "$2" || true
    exit 0
fi
[ "$#" -eq 1 ] && [ "$1" = list ] || exit 1
count=$(($(cat "$FIXTURE/artifact-calls") + 1))
printf '%s\n' "$count" > "$FIXTURE/artifact-calls"
if [ "${FIXTURE_ARTIFACT_FAIL:-0}" -eq 1 ] || [ "$count" -le "${FIXTURE_ARTIFACT_FAILURES:-0}" ]; then
    echo 'fixture Results service unavailable' >&2
    exit 1
fi
[ "$count" -ne "${FIXTURE_ARTIFACT_EMPTY_CALL:-0}" ] || exit 0
# The first FIXTURE_LATE_LISTINGS listings lack the names FIXTURE_LATE: an ended job's last uploads, which the run's
# listing names late (vector-draw.sh settle).
if [ "$count" -le "${FIXTURE_LATE_LISTINGS:-0}" ]; then
    jq -r '.artifacts[].name' "$FIXTURE/artifacts.json" | { grep -Fvx -f <(tr ' ' '\n' <<< "${FIXTURE_LATE:-}") || true; }
else
    jq -r '.artifacts[].name' "$FIXTURE/artifacts.json"
fi
if [ -n "${FIXTURE_PRODUCT_AFTER_JOBS:-}" ] && grep -q '/jobs?' "$FIXTURE/rest-calls"; then
    printf '%s\n' "$FIXTURE_PRODUCT_AFTER_JOBS"
fi
ARTIFACTS
export VECTOR_ARTIFACT_NODE=bash VECTOR_ARTIFACT_HELPER="$work/bin/artifacts"
reset_calls() { : > "$FIXTURE/rest-calls"; printf '0\n' > "$FIXTURE/artifact-calls"; printf '0\n' > "$FIXTURE/find-calls"; }
find_calls() { cat "$FIXTURE/find-calls"; }
rest_calls() { wc -l < "$FIXTURE/rest-calls"; }
job_calls() { grep -c '/jobs?' "$FIXTURE/rest-calls" || true; }
charged() { awk 'END { print NR - 1 }' "$RUNNER_TEMP/vector-rest/$1.tsv"; }

# The run's artifacts, by name.
artifacts()
{
    [ $# -gt 0 ] || { printf '{"artifacts":[]}\n' > "$FIXTURE/artifacts.json"; return 0; }
    printf '%s\n' "$@" | jq -R . | jq -s '{ artifacts: map({ name: . }) }' > "$FIXTURE/artifacts.json"
}
# Attempt $1's jobs: NAME|STATUS|ATTEMPT[|CONCLUSION] each, as the API lists them: a job an earlier attempt ran, which
# this one didn't rerun, carries this attempt's number but started before this attempt (whose start the fake gh gives
# as 15:31:37); ATTEMPT is the attempt that ran it.
jobs()
{
    local attempt=$1
    shift
    [ $# -gt 0 ] || { printf '{ "jobs": [] }\n' > "$FIXTURE/jobs-$attempt.json"; return 0; }
    printf '%s\n' "$@" | jq -R --argjson listed "$attempt" 'split("|") | { name: .[0], status: .[1], run_attempt: $listed,
        started_at: (if (.[2] | tonumber) == $listed then "2026-11-11T15:31:41Z" else "2026-11-11T15:28:15Z" end),
        conclusion: (if (.[3] // "") == "" then null else .[3] end) }' | jq -s '{jobs: (to_entries | map(.value + {id: (.key + 1)}))}' > "$FIXTURE/jobs-$attempt.json"
}
label() { printf '(Clang 23, %s, O3)' "$BUSTER_VECTOR_CONFIGURATIONS"; }
draw() { printf 'Tests on Ubuntu 26.04 (vector, %s, O3) / Vector draw %s, candidate %s %s|%s|%s|%s' "$BUSTER_VECTOR_CONFIGURATIONS" "$1" "$2" "$(label)" "$3" "$4" "${5:-}"; }
collector() { printf "Tests on Ubuntu 26.04 (vector, %s, O3) / Vector draw %s's assignment %s|%s|%s" "$BUSTER_VECTOR_CONFIGURATIONS" "$1" "$(label)" "$2" "$3"; }
output() { sed -n "s/^$1=//p" "$GITHUB_OUTPUT" | tail -n 1; }
record()
{
    printf 'level\t%s\ncandidate\t%s\nrunner\tR%s-%s\ncpu\t%s\ncpus\t4\nprobe\t%s\nmissing\tnone\n' "$1" "$2" "$1" "$2" "$3" "$4" > "$5"
}
draw_script="$root/tools/ci/vector-draw.sh"

# --- The collector ---
export GITHUB_RUN_ATTEMPT=1 GITHUB_OUTPUT="$work/output" GITHUB_ENV="$work/env"
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-5-yes" "$p-1-probe-1-2-no" "$p-1-probe-1-9-yes" "$p-1-probe-1-3-yes" "$p-1-probe-1-12-yes" other-artifact
jobs 1
reset_calls
bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-1-n1x3-n2x5-n3x9-n4x12" ] || fail "an early assignment by rank: $(output name)"
[ "$(output count)" = 0 ] && [ "$(output candidates)" = '[]' ] || fail 'a complete draw asks for another'
[ "$(rest_calls)" -eq 1 ] && [ "$(job_calls)" -eq 0 ] && [ "$(charged assign)" -eq 1 ] || fail 'an artifact-decided collector spends only its opening quota sample'
pass

# By speed class (#2658): the fastest qualifying candidates first, then by number; a verdict without a class last.
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-5-yes3" "$p-1-probe-1-2-no" "$p-1-probe-1-9-yes1" "$p-1-probe-1-3-yes2" "$p-1-probe-1-12-yes" "$p-1-probe-1-7-yes1"
bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-1-n1x7-n2x9-n3x3-n4x5" ] || fail "an assignment by speed class: $(output name)"
pass

# A degraded class-1 runner goes after healthy runners, while healthy classes keep their established preference.
# No extra polling waits for the remaining candidates: degraded and unmeasured CPUs still count as qualified.
artifacts "$p-1-probe-1-1-yes1-t400000000" "$p-1-probe-1-3-yes3-t150000000" "$p-1-probe-1-4-yes2-t100000000" \
    "$p-1-probe-1-8-yes1-t180000000" "$p-1-probe-1-5-yes1" "$p-1-probe-1-12-yes"
reset_calls
bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-1-n1x8-n2x4-n3x3-n4x1" ] || fail "a degraded runner's rank: $(output name)"
grep -qx "$(printf 'probe_fastest_ns\t100000000')" "$RUNNER_TEMP/vector-assignment" || fail "the draw's fastest median"
grep -qx "$(printf 'probe_rank\tcandidate 1 class 1 median_ns 400000000 degraded')" "$RUNNER_TEMP/vector-assignment" || fail 'the degraded runner is not recorded'
[ "$(rest_calls)" -eq 1 ] && [ "$(job_calls)" -eq 0 ] || fail 'timing added REST polls'
pass

# The threshold is strictly greater than twice the fastest median. Another row, attempt or level cannot set it.
artifacts "$p-1-probe-1-1-yes1-t200000001" "$p-1-probe-1-2-yes2-t200000000" "$p-1-probe-1-3-yes3-t100000000" \
    "$p-1-probe-1-4-yes2-t200000001" "$p-2-probe-1-5-yes1-t1" "$p-1-probe-2-6-yes1-t1" "native-O3-1-probe-1-7-yes1-t1"
bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-1-n1x2-n2x3-n3x1-n4x4" ] || fail "the exact degradation boundary: $(output name)"
pass

# Unknown timings remain eligible after measured ones; malformed, zero, signed, oversized and noncanonical numbers
# are unknown, never arithmetic inputs. A known slow runner is still available when fewer healthy runners qualified.
for malformed in '' 0 -1 +1 001 1.5 nan ' 100' '100 ' $'100\t1' 2000000001 999999999999999999999999; do
    artifacts "$p-1-probe-1-1-yes1-t$malformed" "$p-1-probe-1-2-yes2-t100000000" "$p-1-probe-1-3-yes1" "$p-1-probe-1-4-yes1-t400000000"
    bash "$draw_script" assign 1 12 4 > "$work/log"
    [ "$(output name)" = "$p-1-assign-1-n1x2-n2x4-n3x1-n4x3" ] || fail "a malformed median '$malformed': $(output name)"
    [ "$(output count)" = 0 ] || fail 'an unknown time lost an otherwise qualified candidate'
done
pass

# Identical artifacts count once; contradictory timings cannot supply a false fastest reference. A conflicting ISA
# answer fails closed. Listing order cannot change either the baseline or the assignment.
duplicates=("$p-1-probe-1-1-yes1-t1" "$p-1-probe-1-1-yes1-t100000000" "$p-1-probe-1-2-yes2-t120000000"
    "$p-1-probe-1-2-yes2-t120000000" "$p-1-probe-1-3-yes3-t140000000" "$p-1-probe-1-4-yes3-t150000000"
    "$p-1-probe-1-5-yes1-t1" "$p-1-probe-1-5-no")
artifacts "${duplicates[@]}"
bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-1-n1x2-n2x3-n3x4-n4x1" ] || fail "duplicate probe records: $(output name)"
grep -qx "$(printf 'probe_fastest_ns\t120000000')" "$RUNNER_TEMP/vector-assignment" || fail 'a contradictory probe supplied the fastest time'
reversed=()
for ((index = ${#duplicates[@]} - 1; index >= 0; index -= 1)); do reversed+=("${duplicates[index]}"); done
artifacts "${reversed[@]}"
bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-1-n1x2-n2x3-n3x4-n4x1" ] || fail 'probe listing order changes the rank'
pass

# A first draw of another size than 3 per item is refused.
if bash "$draw_script" assign 1 6 4 > "$work/log" 2>&1; then fail 'a first draw of 6 candidates for 4 items'; fi
grep -q 'at least 3 per item' "$work/log" || fail 'a first draw of the wrong size refused without its reason'
pass

artifacts "$p-1-assign-1" "$p-1-probe-2-5-yes" "$p-1-probe-2-2-no" "$p-1-probe-2-11-yes" "$p-1-probe-2-1-no"
jobs 1 "$(draw 2 3 completed 1)" "$(draw 2 4 completed 1)" "$(draw 2 6 in_progress 1)"
bash "$draw_script" assign 2 6 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-2-n1x5-n2x11" ] || fail "an assignment once every candidate decided or ended: $(output name)"
[ "$(output count)" = 8 ] && [ "$(output candidates)" = '[1, 2, 3, 4, 5, 6, 7, 8]' ] || fail 'the next draw: 4 per missing item'
pass

# Too few decided: the limit (2 s here) assigns what qualified, with a warning.
jobs 1
bash "$draw_script" assign 2 12 4 > "$work/log" 2>&1
grep -q '::warning title=Vector draw::' "$work/log" || fail 'a collector past its limit warns'
[ "$(output name)" = "$p-1-assign-2-n1x5-n2x11" ] || fail 'a collector past its limit assigns what qualified'
pass

# A second draw: the first's items aren't missing, the costliest missing first.
artifacts "$p-1-assign-1-n1x5-n3x11" "$p-1-probe-2-2-yes" "$p-1-probe-2-7-yes" "$p-1-probe-2-1-no"
bash "$draw_script" assign 2 8 5 > "$work/log"
[ "$(output name)" = "$p-1-assign-2-n2x2-n4x7" ] || fail "a second draw's assignment: $(output name)"
[ "$(output count)" = 0 ] || fail 'a second draw that covers its items asks for another'
pass

# Nobody qualified: an empty assignment, which the waiting candidates and the verdict read.
artifacts "$p-1-probe-1-1-no" "$p-1-probe-1-2-no"
bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(output name)" = "$p-1-assign-1" ] || fail 'a draw where nobody qualified'
pass

# The pool of four configurations: 16 items, 48 candidates in the first draw, the costliest first across them.
export BUSTER_VECTOR_CONFIGURATIONS='none address thread memory'
qualifying=()
for candidate in 2 4 7 9 10 13 15 20 21 22 30 31 40; do qualifying+=("$p-1-probe-1-$candidate-yes"); done
artifacts "${qualifying[@]}"
jobs 1
bash "$draw_script" assign 1 48 4 > "$work/log" 2>&1
[ "$(output name)" = "$p-1-assign-1-m1x2-m2x4-m3x7-m4x9-a1x10-a2x13-a3x15-a4x20-t1x21-t2x22-t3x30-t4x31-n1x40" ] || fail "a pool's first draw by cost: $(output name)"
[ "$(output count)" = 12 ] || fail "a pool's next draw: 4 per missing item, $(output count)"
pass
artifacts "$p-1-assign-1-m1x2-m2x4-m3x7-m4x9-a1x10-a2x13-a3x15-a4x20-t1x21-t2x22-t3x30-t4x31-n1x40" "$p-1-probe-2-3-yes" "$p-1-probe-2-5-yes"
jobs 1 "$(draw 2 1 completed 1)" "$(draw 2 2 completed 1)" "$(draw 2 4 completed 1)" "$(draw 2 6 completed 1)" "$(draw 2 7 completed 1)" "$(draw 2 8 completed 1)" "$(draw 2 9 completed 1)" "$(draw 2 10 completed 1)" "$(draw 2 11 completed 1)" "$(draw 2 12 completed 1)"
bash "$draw_script" assign 2 12 5 > "$work/log" 2>&1
[ "$(output name)" = "$p-1-assign-2-n2x3-n3x5" ] && [ "$(output count)" = 5 ] || fail "a pool's second draw: $(output name), $(output count)"
pass
# Configurations whose initials agree, or items that aren't a configuration's shards 1 to N, are refused.
if BUSTER_VECTOR_CONFIGURATIONS='none nothing' bash "$draw_script" assign 1 12 4 > "$work/log" 2>&1; then fail 'two configurations of one initial'; fi
if BUSTER_VECTOR_ITEMS='n1 n2 n4' BUSTER_VECTOR_CONFIGURATIONS=none bash "$draw_script" assign 1 9 4 > "$work/log" 2>&1; then fail 'a configuration without its shard 3'; fi
if BUSTER_VECTOR_ITEMS='n1 n2 n2' BUSTER_VECTOR_CONFIGURATIONS=none bash "$draw_script" assign 1 9 4 > "$work/log" 2>&1; then fail 'a shard twice'; fi
if BUSTER_VECTOR_ITEMS='m1 m2' BUSTER_VECTOR_CONFIGURATIONS=none bash "$draw_script" assign 1 6 4 > "$work/log" 2>&1; then fail 'a row without its items'; fi
pass

# --- The candidates ---
export BUSTER_VECTOR_CONFIGURATIONS=none
take()
{
    reset_calls
    : > "$GITHUB_ENV"
    record "$1" "$2" "AMD EPYC 9V45" "$3" "$work/record"
    bash "$draw_script" take "$1" "$2" "$3" "$work/record" > "$work/log" 2>&1
}
setting() { sed -n "s/^$1=//p" "$GITHUB_ENV"; }
artifacts "$p-1-assign-1-n1x3-n2x5-n3x9-n4x12"
jobs 1
mkdir -p "$work/take-clock"
printf '#!/bin/sh\nprintf "%%s\\n" "$1" >> "$SLEEPS"\n' > "$work/take-clock/sleep"
chmod +x "$work/take-clock/sleep"
for failures in 0 1; do
    : > "$work/take-clock/sleeps"
    SLEEPS="$work/take-clock/sleeps" PATH="$work/take-clock:$PATH" VECTOR_DRAW_POLL=15 VECTOR_DRAW_TAKE_LIMIT=60 \
        FIXTURE_ARTIFACT_FAILURES="$failures" FIXTURE_LATE_LISTINGS=5 FIXTURE_LATE="$p-1-assign-1-n1x3-n2x5-n3x9-n4x12" take 1 9 qualified
    expected='3 3 5 5 10 '
    if [ "$failures" -eq 1 ]; then expected='30 15 15 15 15 '; fi
    [ "$(tr '\n' ' ' < "$work/take-clock/sleeps")" = "$expected" ] && [ "$(rest_calls)" -eq 0 ] && \
        [ "$(setting BUSTER_VECTOR_ITEM)" = n3 ] || fail 'early assignment polling or service-error backoff'
done
pass
# Progressive assign polling (3, 3, 5, 5, 10 then poll) clears early schedule on Results listing failure.
artifacts "$p-1-probe-1-3-yes" "$p-1-probe-1-5-yes" "$p-1-probe-1-9-yes" "$p-1-probe-1-12-yes"
for failures in 0 1; do
    : > "$work/take-clock/sleeps"
    reset_calls
    : > "$GITHUB_OUTPUT"
    SLEEPS="$work/take-clock/sleeps" PATH="$work/take-clock:$PATH" VECTOR_DRAW_POLL=15 VECTOR_DRAW_COLLECT_LIMIT=120 \
        FIXTURE_ARTIFACT_FAILURES="$failures" FIXTURE_LATE_LISTINGS=6 FIXTURE_LATE="$p-1-probe-1-12-yes" \
        bash "$draw_script" assign 1 12 4 > "$work/log" 2>&1 || fail "assign progressive backoff ($failures)"
    expected='3 3 5 5 10 15 '
    if [ "$failures" -eq 1 ]; then expected='30 15 15 15 15 15 '; fi
    [ "$(tr '\n' ' ' < "$work/take-clock/sleeps")" = "$expected" ] && \
        [ "$(output name)" = "$p-1-assign-1-n1x3-n2x5-n3x9-n4x12" ] || fail "assign progressive polling ($failures): $(tr '\n' ' ' < "$work/take-clock/sleeps")"
done
pass
artifacts "$p-1-assign-1-n1x3-n2x5-n3x9-n4x12"
take 1 9 qualified || fail 'a candidate that takes its item'
[ "$(rest_calls)" -eq 0 ] && [ "$(charged take)" -eq 0 ] || fail 'a first-attempt candidate uses REST'
[ "$(setting BUSTER_VECTOR_ITEM)" = n3 ] && [ "$(setting BUSTER_SHARD)" = 3 ] && [ "$(setting BUSTER_SANITIZER)" = none ] || fail 'the item a candidate takes'
[ "$(setting BUSTER_VECTOR_SHARDS)" = 4 ] && [ "$(setting BUSTER_VECTOR_BUILDER)" = 0 ] || fail "the item's shard count and builder"
grep -qx "$(printf 'decision\ttook n3')" "$work/record" && grep -qx 'Vector item n3: none, shard 3 of 4' "$work/log" || fail "the take's record and costs line"
take 1 3 qualified && [ "$(setting BUSTER_VECTOR_BUILDER)" = 1 ] || fail "item 1's holder builds its configuration's product"
take 1 10 qualified || fail 'a candidate ranked out'
[ ! -s "$GITHUB_ENV" ] && grep -q "$(printf 'decision\tredraw: candidates of a higher rank')" "$work/record" || fail 'a candidate ranked out takes nothing'
take 1 2 'unqualified (status 1)' || fail 'a candidate that does not qualify'
[ ! -s "$GITHUB_ENV" ] && grep -q "$(printf 'decision\tredraw: the CPU does not qualify')" "$work/record" || fail 'a CPU that does not qualify takes nothing'
artifacts "$p-1-probe-1-3-yes"
take 1 3 qualified || fail 'a candidate whose collector never assigns'
[ ! -s "$GITHUB_ENV" ] && grep -q '::warning' "$work/log" || fail 'a candidate without an assignment ends as a redraw'
pass
# A pool's candidate takes its configuration's settings.
export BUSTER_VECTOR_CONFIGURATIONS='none address thread memory'
artifacts "$p-1-assign-1-m1x2-t3x4-a2x6"
take 1 4 qualified || fail "a pool's candidate"
[ "$(setting BUSTER_SANITIZER)" = thread ] && [ "$(setting BUSTER_SHARD)" = 3 ] && [ "$(setting BUSTER_VECTOR_ITEM)" = t3 ] || fail "a pool's candidate's configuration"
grep -qx 'Vector item t3: thread, shard 3 of 4' "$work/log" || fail "a pool's costs line"
export BUSTER_VECTOR_CONFIGURATIONS=none
pass

# A rerun of the failed jobs (attempt 2, whose collectors didn't run again): the holder retakes its item.
export GITHUB_RUN_ATTEMPT=2
artifacts "$p-1-assign-1-n1x3-n2x5" "$p-1-assign-2-n3x1-n4x6" "$p-1-evidence-n1"
jobs 2 "$(collector 1 completed 1)" "$(collector 2 completed 1)" "$(draw 2 6 in_progress 2)"
take 2 6 qualified || fail 'a rerun holder that qualifies'
[ "$(setting BUSTER_SHARD)" = 4 ] && grep -qx "$(printf 'decision\ttook n4 again (assigned in attempt 1)')" "$work/record" || fail 'a rerun holder retakes its item'
if take 2 6 'unqualified (status 1)'; then fail 'a rerun holder on a CPU that does not qualify passes'; fi
[ ! -s "$GITHUB_ENV" ] && grep -q 'No test failed: rerun the failed jobs to draw again' "$work/log" || fail 'a rerun holder that does not qualify asks to draw again'
take 2 7 qualified || fail 'a rerun candidate that held nothing'
[ ! -s "$GITHUB_ENV" ] && grep -q "$(printf 'decision\tredraw: it held no item')" "$work/record" || fail 'a rerun candidate that held nothing takes nothing'
# Rerunning every job: the collector runs in this attempt, so its assignment decides.
jobs 2 "$(collector 2 queued 2)" "$(draw 2 6 in_progress 2)"
artifacts "$p-1-assign-2-n3x1-n4x6" "$p-2-assign-2-n3x2"
take 2 2 qualified || fail 'a candidate of a full rerun'
[ "$(setting BUSTER_SHARD)" = 3 ] || fail "a full rerun's candidate takes its new item"
pass

# --- The products ---
export BUSTER_VECTOR_CONFIGURATIONS='none address thread memory' GITHUB_RUN_ATTEMPT=1
product()
{
    reset_calls
    : > "$GITHUB_OUTPUT"
    bash "$draw_script" product "$1" > "$work/log" 2>&1
}
# Item 1 of thread is draw 2's candidate 4; its product is published.
artifacts "$p-1-assign-1-m1x2-t2x3" "$p-1-assign-2-t1x4" "$products-1-thread-$sha" "$products-1-memory-$other"
jobs 1 "$(draw 2 4 in_progress 1)" "$(draw 1 2 in_progress 1)"
product thread || { cat "$work/log"; fail 'a published product'; }
[ "$(rest_calls)" -eq 0 ] && [ "$(charged product)" -eq 0 ] || fail 'a published first-attempt product reads jobs'
[ "$(output name)" = "$products-1-thread-$sha" ] && [ "$(output digest)" = "$sha" ] || fail "the product's name and digest: $(output name)"
[ "$(find_calls)" -eq 1 ] || fail "a served product took $(find_calls) lookups"
pass
# Listed before the download's lookup serves it (#3301): it waits for the lookup, and names nothing until then.
FIXTURE_FIND_MISSES=2 product thread || { cat "$work/log"; fail 'a listed product the lookup serves late'; }
[ "$(find_calls)" -eq 3 ] && [ "$(output name)" = "$products-1-thread-$sha" ] || fail "a late-served product: $(find_calls) lookups, $(output name)"
grep -q 'lookup served thread.s product after' "$work/log" || fail 'a late-served product without its wait'
# Restore the normal product fixture for the lookup checks below.
artifacts "$p-1-assign-1-m1x2-t2x3" "$p-1-assign-2-t1x4" "$products-1-thread-$sha" "$products-1-memory-$other"
# Two failed listings back off on the service-error schedule. Once listings succeed, the wait for
# publication uses its own interval, even when the draw's normal poll is longer.
(
    sleep() { printf '%s\n' "$1" >> "$FIXTURE/product-pauses"; }
    export -f sleep
    : > "$FIXTURE/product-pauses"
    VECTOR_DRAW_POLL=15 VECTOR_DRAW_PRODUCT_POLL=10 FIXTURE_ARTIFACT_FAILURES=2 \
        FIXTURE_LATE_LISTINGS=4 FIXTURE_LATE="$products-1-thread-$sha" product thread || exit 1
    printf '30\n60\n10\n' | cmp - "$FIXTURE/product-pauses" || exit 1
    [ "$(output digest)" = "$sha" ] || exit 1
    : > "$FIXTURE/product-pauses"
    unset VECTOR_DRAW_PRODUCT_POLL
    VECTOR_DRAW_POLL=15 FIXTURE_ARTIFACT_FAILURES=2 \
        FIXTURE_LATE_LISTINGS=4 FIXTURE_LATE="$products-1-thread-$sha" product thread || exit 1
    printf '30\n60\n4\n' | cmp - "$FIXTURE/product-pauses" || exit 1
    [ "$(output digest)" = "$sha" ]
) || { cat "$work/log"; fail 'product lookup backoff and recovery'; }
pass
# The lookup never serves it, or always fails: it fails closed, naming no product for the download.
for variant in misses fail; do
    if [ "$variant" = misses ]; then
        if FIXTURE_FIND_MISSES=1000000 product thread; then fail 'a product the lookup never serves'; fi
    elif FIXTURE_FIND_FAIL=1 product thread; then
        fail 'a product whose lookup always fails'
    fi
    grep -q "the download's lookup of it found none" "$work/log" || { cat "$work/log"; fail "a never-served product without its reason ($variant)"; }
    [ -z "$(output name)" ] || fail "a never-served product was named ($variant)"
done
pass
# Not yet published while its builder runs: the limit fails it.
artifacts "$p-1-assign-1-m1x2-t2x3" "$p-1-assign-2-t1x4"
if product thread; then fail 'a product never published'; fi
grep -q 'no product of thread' "$work/log" || fail 'an unpublished product failed without its reason'
# Its builder ended without one: it fails at once.
jobs 1 "$(draw 2 4 completed 1 failure)"
if product thread; then fail "a product whose builder failed"; fi
grep -q 'ended (failure) in attempt 1 without publishing' "$work/log" || fail "a builder's failure without its reason"
# Item 1 not assigned yet: it waits; after the last draw (4) assigned it to none, it fails at once.
artifacts "$p-1-assign-1-m1x2-t2x3"
if product thread; then fail 'a product without a builder'; fi
grep -q 'no product of thread' "$work/log" || fail 'a builder not yet drawn fails only at the limit'
artifacts "$p-1-assign-1-m1x2-t2x3" "$p-1-assign-2" "$p-1-assign-3" "$p-1-assign-4"
if product thread; then fail 'a product that no candidate can build'; fi
grep -q 'No candidate holds item t1' "$work/log" || fail 'an unbuildable product without its reason'
# Two products of one configuration in the builder's attempt: refused.
artifacts "$p-1-assign-1-m1x2-t2x3" "$p-1-assign-2-t1x4" "$products-1-thread-$sha" "$products-1-thread-$other"
jobs 1 "$(draw 2 4 completed 1 success)"
if product thread; then fail 'two products'; fi
grep -q 'has 2 products of thread' "$work/log" || fail 'two products without their reason'
pass
# A rerun of the failed jobs: the builder didn't rerun, so its earlier attempt's product stands; a builder that reruns
# publishes this attempt's, which its items wait for.
export GITHUB_RUN_ATTEMPT=2
artifacts "$p-1-assign-1-m1x2-t2x3" "$p-1-assign-2-t1x4" "$products-1-thread-$sha"
jobs 2 "$(draw 2 4 completed 1 success)" "$(draw 1 3 in_progress 2)"
product thread || { cat "$work/log"; fail "an earlier attempt's product"; }
[ "$(output digest)" = "$sha" ] || fail "an earlier attempt's product's digest"
jobs 2 "$(draw 2 4 in_progress 2)" "$(draw 1 3 in_progress 2)"
if product thread; then fail "a rerun builder's earlier product"; fi
artifacts "$p-1-assign-1-m1x2-t2x3" "$p-1-assign-2-t1x4" "$products-1-thread-$sha" "$products-2-thread-$other"
product thread && [ "$(output digest)" = "$other" ] || fail "a rerun builder's new product"
# Rerunning every job: attempt 2's assignments and its builder.
artifacts "$p-1-assign-1-m1x2-t1x3" "$p-2-assign-1-t1x5" "$products-1-thread-$sha" "$products-2-thread-$other"
jobs 2 "$(draw 1 5 completed 2 success)" "$(draw 1 3 completed 2 success)"
product thread && [ "$(output digest)" = "$other" ] || fail "a full rerun's product"
if product none; then fail 'a configuration without a product'; fi
if product race; then fail 'a configuration the row lacks'; fi
pass

# --- The verdict ---
export BUSTER_VECTOR_CONFIGURATIONS=none
records="$work/records"
evidence()
{
    local at=$1 item=$2 level=$3 candidate=$4 decision=${5:-took $2} product=${6:-}
    [ -n "$product" ] || { if [ "${item:1}" = 1 ]; then product="built $sha"; else product="installed $sha"; fi; }
    mkdir -p "$records/$p-$at-evidence-$item"
    record "$level" "$candidate" "Intel Xeon 8370C" qualified "$records/$p-$at-evidence-$item/record"
    printf 'decision\t%s\ntarget\t-march=x86-64-v4\nhost-vector\t1\nkernels\ttest-link: passed\nitem\t%s\nconfiguration\t%s\nshard\t%s\nproduct\t%s\nsuite\tpassed\n' \
        "$decision" "$item" "$BUSTER_VECTOR_CONFIGURATIONS" "${item:1}" "$product" >> "$records/$p-$at-evidence-$item/record"
    ledger "$p-$at-rest-draw-$level-$candidate" take 0
    if [[ "$product" == installed\ * ]]; then ledger "$p-$at-rest-draw-$level-$candidate" product 0; fi
}
# Uploaded ledgers are independent fixtures: each line is one charged request, including failed requests.
ledger()
{
    local directory="$records/$1" command=$2 requests=${3:-0} i
    mkdir -p "$directory"
    printf 'request\tstatus\tremaining\treset\tendpoint\n' > "$directory/$command.tsv"
    for ((i = 1; i <= requests; i += 1)); do
        printf '%s\t200\t%s\t4102444800\trepos/buster14a/buster/actions/runs/7/attempts/1\n' "$i" "$((900 - i))" >> "$directory/$command.tsv"
    done
}
verdict() { reset_calls; bash "$draw_script" verdict "$records" > "$work/log" 2>&1; }
debug() { cat "$work/log" >&2; }
rm -rf -- "$records"
mkdir -p "$records/$p-1-assign-1-n1x3-n2x5-n3x9" "$records/$p-1-draw-1-3"
ledger "$p-1-rest-collect-1" assign 1
ledger "$p-1-rest-draw-1-3" take 0
record 1 3 "AMD EPYC 9V45" qualified "$records/$p-1-draw-1-3/record"
printf 'decision\ttook n1\n' >> "$records/$p-1-draw-1-3/record"
export GITHUB_RUN_ATTEMPT=1
evidence 1 n1 1 3; evidence 1 n2 1 5; evidence 1 n3 1 9
if verdict; then fail 'an item without a holder passes'; fi
grep -q 'incomplete: no qualifying CPU drawn for item(s) n4' "$work/log" || { debug; fail 'an unheld item is incomplete'; }
mkdir -p "$records/$p-1-assign-2-n4x2"
ledger "$p-1-rest-collect-2" assign 0
evidence 1 n4 2 2
verdict || fail "every item's holder passing fails: $(cat "$work/log")"
grep -q "| n4 | none | 4 | 2 | 2 | 1 | Intel Xeon 8370C | installed ${sha:0:12} | passed |" "$work/log" || { debug; fail "the verdict's table"; }
grep -q '| 1 | 1 | 3 | AMD EPYC 9V45 | qualified | took n1 |' "$work/log" || fail "the verdict's draws"
grep -Fq 'Counted **2 REST requests**' "$work/log" || fail 'the verdict includes its own quota sample in the request count'
grep -Fq 'Hard first-attempt ceiling: **16** (480 at 30 runs/hour).' "$work/log" || fail 'the PR request ceiling leaves room at thirty runs per hour'
pass

rm -- "$records/$p-1-rest-collect-2/assign.tsv"
if verdict; then fail 'an assignment without its REST ledger passes'; fi
grep -q 'REST accounting is incomplete' "$work/log" || fail 'missing request evidence is not reported'
ledger "$p-1-rest-collect-2" assign 0
pass

rm -- "$records/$p-1-rest-draw-1-5/product.tsv"
if verdict; then fail 'a passing product consumer without its request ledger passes'; fi
grep -q 'REST accounting is incomplete' "$work/log" || fail 'missing product request evidence is not reported'
ledger "$p-1-rest-draw-1-5" product 0
: > "$records/$p-1-rest-collect-2/assign.tsv"
if verdict; then fail 'an empty ledger passes as zero requests'; fi
grep -q 'invalid REST ledger' "$work/log" || fail 'an empty ledger was not rejected'
ledger "$p-1-rest-collect-2" assign 0
pass

# Evidence by another candidate than the holder, incomplete evidence, or an item 1 that didn't build, doesn't count.
evidence 1 n2 1 6
if verdict; then fail "another candidate's evidence passes"; fi
grep -q "Item(s) n2 have no single passing" "$work/log" || fail "another candidate's evidence fails the item"
evidence 1 n2 1 5
sed -i '/^kernels/d' "$records/$p-1-evidence-n2/record"
if verdict; then fail 'evidence without the kernels passes'; fi
for field in cpu target; do
    evidence 1 n2 1 5
    sed -i "/^${field}\t/d" "$records/$p-1-evidence-n2/record"
    if verdict; then fail "evidence without $field passes"; fi
done
evidence 1 n2 1 5
sed -i 's/^kernels\t.*/kernels\ttest-link: failed/' "$records/$p-1-evidence-n2/record"
if verdict; then fail 'a failed kernel test passes'; fi
evidence 1 n2 1 5
evidence 1 n1 1 3 'took n1' "installed $sha"
if verdict; then fail "an item 1 that installed its product passes"; fi
evidence 1 n1 1 3 'took n1' 'built'
if verdict; then fail "a product without its digest passes"; fi
evidence 1 n1 1 3
evidence 1 n2 1 5 'took n2' "built $sha"
if verdict; then fail "an item that built its own product passes"; fi
evidence 1 n2 1 5
verdict || fail "the restored evidence fails: $(cat "$work/log")"
pass

# A rerun of the failed jobs: attempt 1's assignments stand, and the holder's later pass counts.
rm -rf -- "$records/$p-1-evidence-n3"
export GITHUB_RUN_ATTEMPT=2
if verdict; then fail 'a failed item passes'; fi
evidence 2 n3 1 9 'took n3 again (assigned in attempt 1)'
verdict || fail "a rerun holder's pass fails: $(cat "$work/log")"
grep -q '| n3 | none | 3 | 1 | 9 | 2 | Intel Xeon 8370C |' "$work/log" || fail "the rerun's row"
# Rerunning every job: attempt 3's assignments replace the earlier ones, and the earlier passes don't count.
export GITHUB_RUN_ATTEMPT=3
mkdir -p "$records/$p-3-assign-1-n1x1-n2x2-n3x3-n4x4"
ledger "$p-3-rest-collect-1" assign 1
if verdict; then fail "a full rerun passes on an earlier attempt's executions"; fi
evidence 3 n1 1 1; evidence 3 n2 1 2; evidence 3 n3 1 3; evidence 3 n4 1 4
verdict || fail "a full rerun's executions fail: $(cat "$work/log")"
pass

# A pool's verdict: every configuration's items, each evidence of its own configuration.
rm -rf -- "$records"
export BUSTER_VECTOR_CONFIGURATIONS='none thread' GITHUB_RUN_ATTEMPT=1
mkdir -p "$records/$p-1-assign-1-t1x1-t2x2-t3x3-t4x4-n1x5-n2x6-n3x7-n4x8"
ledger "$p-1-rest-collect-1" assign 1
for item in t1 t2 t3 t4 n1 n2 n3 n4; do
    BUSTER_VECTOR_CONFIGURATIONS=$([ "${item:0:1}" = t ] && echo thread || echo none) evidence 1 "$item" 1 "$(( $(printf '%s\n' t1 t2 t3 t4 n1 n2 n3 n4 | grep -nx "$item" | cut -d : -f 1) ))"
done
verdict || fail "a pool's executions fail: $(cat "$work/log")"
grep -q '| t3 | thread | 3 | 1 | 3 | 1 |' "$work/log" || { debug; fail "a pool's table"; }
BUSTER_VECTOR_CONFIGURATIONS=none evidence 1 t3 1 3
if verdict; then fail "an item's evidence of another configuration passes"; fi

# A failing Results listing doubles the pause to the cap. The fourth listing succeeds but is empty, resetting the
# pause; the fifth supplies the assignment's inputs. Failures depend on artifact calls, never REST request ordering.
mkdir -p "$work/flaky"
cat > "$work/flaky/sleep" <<'SLEEP'
#!/usr/bin/env bash
printf '%s\n' "$1" >> "$SLEEPS"
SLEEP
chmod +x "$work/flaky/sleep"
: > "$work/flaky/sleeps"
export BUSTER_VECTOR_CONFIGURATIONS=none GITHUB_RUN_ATTEMPT=1
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-5-yes" "$p-1-probe-1-9-yes" "$p-1-probe-1-3-yes" "$p-1-probe-1-12-yes"
jobs 1
reset_calls
FIXTURE_ARTIFACT_FAILURES=3 FIXTURE_ARTIFACT_EMPTY_CALL=4 SLEEPS="$work/flaky/sleeps" PATH="$work/flaky:$PATH" \
    VECTOR_DRAW_POLL=2 VECTOR_DRAW_POLL_LIMIT=5 VECTOR_DRAW_COLLECT_LIMIT=600 bash "$draw_script" assign 1 12 4 > "$work/log"
[ "$(tr '\n' ' ' < "$work/flaky/sleeps")" = '4 5 5 2 ' ] || fail "a failing listing's back-off: $(tr '\n' ' ' < "$work/flaky/sleeps")"
[ "$(output name)" = "$p-1-assign-1-n1x3-n2x5-n3x9-n4x12" ] || fail "the assignment after the back-off: $(output name)"
[ "$(rest_calls)" -eq 2 ] && [ "$(job_calls)" -eq 1 ] || fail 'artifact retries consume REST requests'
pass

# A bounded jobs snapshot must page all 101 jobs, and charge both requests. A failed page is never a partial
# decision: the builder on the first page has failed, but an incomplete snapshot cannot establish that identity.
export BUSTER_VECTOR_CONFIGURATIONS=none GITHUB_RUN_ATTEMPT=1
many_jobs=("$(draw 1 3 completed 1 failure)")
for ((i = 2; i <= 101; i += 1)); do many_jobs+=("unrelated $i|completed|1|success"); done
jobs 1 "${many_jobs[@]}"
artifacts "$p-1-assign-1-n1x3"
if product none; then fail 'a completed builder without its product'; fi
grep -q 'ended (failure) in attempt 1 without publishing' "$work/log" || fail 'a paginated builder failure lost its reason'
[ "$(rest_calls)" -eq 2 ] && [ "$(charged product)" -eq 2 ] || fail 'both jobs pages were not counted'
grep -q 'page=1$' "$FIXTURE/rest-calls" && grep -q 'page=2$' "$FIXTURE/rest-calls" || fail 'the paginated jobs snapshot skipped a page'
pass

if FIXTURE_FAIL_PAGE=2 product none; then fail 'a missing product with a failed jobs page'; fi
grep -q 'no product of none' "$work/log" || fail 'a partial jobs snapshot decided the builder ended'
[ "$(rest_calls)" -eq 2 ] && [ "$(charged product)" -eq 2 ] || fail 'a failed jobs page or retry escaped the allowance'
grep -q "$(printf '^2\t503\t')" "$RUNNER_TEMP/vector-rest/product.tsv" || fail 'the failed page was not charged'
pass

# Waiting through many successful artifact polls does not repeat the jobs snapshot. A third page would exceed
# the product waiter's allowance, so even a completed builder in its first page remains unproven.
for ((i = 102; i <= 201; i += 1)); do many_jobs+=("unrelated $i|completed|1|success"); done
jobs 1 "${many_jobs[@]}"
if product none; then fail 'an unpublished product after an over-budget jobs snapshot'; fi
grep -q 'no product of none' "$work/log" || fail 'a truncated over-budget snapshot decided builder completion'
[ "$(rest_calls)" -eq 2 ] && [ "$(charged product)" -eq 2 ] || fail 'a product waiter exceeded two jobs pages'
[ "$(cat "$FIXTURE/artifact-calls")" -gt 2 ] || fail 'the repeated artifact wait was not exercised'
pass

# A builder's final marker proves it cannot publish any more, without any jobs request.
artifacts "$p-1-assign-1-n1x3" "$p-1-builder-none-ended"
if product none; then fail 'an ended builder without its product'; fi
grep -q 'ended (publication finished)' "$work/log" || fail 'the builder-ended marker did not explain failure'
[ "$(rest_calls)" -eq 0 ] && [ "$(charged product)" -eq 0 ] || fail 'a builder-ended marker still lists jobs'
pass

# The product appears after the builder's completion was read. The first artifact snapshot is now stale and must
# be refreshed before a completed job can be diagnosed as failed publication.
jobs 1 "$(draw 1 3 completed 1 success)"
artifacts "$p-1-assign-1-n1x3"
FIXTURE_PRODUCT_AFTER_JOBS="$products-1-none-$sha" product none || { cat "$work/log"; fail 'a product published between artifact and jobs reads'; }
[ "$(output digest)" = "$sha" ] && [ "$(cat "$FIXTURE/artifact-calls")" -ge 2 ] || fail 'the product snapshot was not refreshed after the completed status'
[ "$(rest_calls)" -eq 1 ] || fail 'a completed builder required repeated jobs reads'
pass

# Reserve observations stop new REST requests while artifact-only assignment can still finish. The exhausted
# response is itself counted. No headers likewise stops further requests instead of assuming quota is available.
for mode in reserve headers; do
    artifacts "$p-1-probe-1-3-yes"
    jobs 1
    reset_calls
    : > "$GITHUB_OUTPUT"
    if [ "$mode" = reserve ]; then
        FIXTURE_REMAINING=100 VECTOR_DRAW_COLLECT_LIMIT=0 bash "$draw_script" assign 1 12 4 > "$work/log" 2>&1
        grep -q 'preserving the REST reserve' "$work/log" || fail 'the low-quota response did not preserve its reserve'
    else
        FIXTURE_OMIT_HEADERS=1 VECTOR_DRAW_COLLECT_LIMIT=0 bash "$draw_script" assign 1 12 4 > "$work/log" 2>&1
        grep -q 'lacks valid quota headers' "$work/log" || fail 'missing headers did not close further REST reads'
    fi
    [ "$(output name)" = "$p-1-assign-1-n1x3" ] || fail 'a REST guard blocked an artifact-derived assignment'
    [ "$(rest_calls)" -eq 1 ] && [ "$(job_calls)" -eq 0 ] || fail 'a REST guard allowed another request'
    pass
done

# A wholly failed artifact read, or an earlier assignment absent from a successful read, is never empty evidence
# authorizing a new assignment. Both must leave GITHUB_OUTPUT empty at the deadline, even with every REST read failed.
reset_calls
: > "$GITHUB_OUTPUT"
if FIXTURE_HTTP_STATUS=503 FIXTURE_ARTIFACT_FAIL=1 VECTOR_DRAW_COLLECT_LIMIT=0 bash "$draw_script" assign 1 12 4 > "$work/log" 2>&1; then
    fail 'a collector published an assignment without any successful artifact read'
fi
[ ! -s "$GITHUB_OUTPUT" ] && grep -q 'no complete artifact listing' "$work/log" || fail 'a failed artifact read published partial output'
[ "$(rest_calls)" -eq 1 ] && [ "$(charged assign)" -eq 1 ] || fail 'a failed quota sample was not charged'
pass
reset_calls
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-2-1-yes" "$p-1-probe-2-2-yes" "$p-1-probe-2-3-yes" "$p-1-probe-2-4-yes"
if VECTOR_DRAW_COLLECT_LIMIT=0 bash "$draw_script" assign 2 4 4 > "$work/log" 2>&1; then fail 'a later draw assigned without its earlier assignment'; fi
[ ! -s "$GITHUB_OUTPUT" ] && grep -q 'earlier assignment is missing or ambiguous' "$work/log" || fail 'an unknown earlier assignment was treated as empty'
[ "$(rest_calls)" -eq 0 ] || fail 'missing assignment polling reached REST'
pass

# A rerun needs a complete, valid job identity before reusing old artifacts. A low reserve or malformed snapshot
# cannot turn unknown identity into "the collector/builder did not rerun".
export GITHUB_RUN_ATTEMPT=2
artifacts "$p-1-assign-1-n1x3-n2x5" "$products-1-none-$sha"
jobs 2 "$(collector 1 completed 1)" "$(draw 1 3 completed 1 success)" "$(draw 1 5 in_progress 2)"
if FIXTURE_REMAINING=100 take 1 5 qualified; then fail 'a rate-limited rerun reused its earlier assignment'; fi
[ ! -s "$GITHUB_ENV" ] && grep -q 'refusing an earlier assignment' "$work/log" || fail 'the rerun assignment failure was not explicit'
[ "$(rest_calls)" -eq 1 ] && [ "$(job_calls)" -eq 0 ] || fail 'a rerun candidate consumed its reserve'
if FIXTURE_REMAINING=100 product none; then fail 'a rate-limited rerun reused its earlier product'; fi
[ ! -s "$GITHUB_OUTPUT" ] && grep -q 'refusing an earlier product' "$work/log" || fail 'the rerun product failure was not explicit'
[ "$(rest_calls)" -eq 1 ] && [ "$(job_calls)" -eq 0 ] || fail 'a rerun product waiter consumed its reserve'
pass

many_jobs=("$(collector 1 completed 1)" "$(draw 1 3 completed 1 success)" "$(draw 1 5 in_progress 2)")
for ((i = 4; i <= 101; i += 1)); do many_jobs+=("unrelated $i|completed|1|success"); done
jobs 2 "${many_jobs[@]}"
take 1 5 qualified || { cat "$work/log"; fail 'a rerun with a complete two-page identity'; }
[ "$(setting BUSTER_VECTOR_ITEM)" = n2 ] && [ "$(rest_calls)" -eq 3 ] || fail 'a rerun failed to charge its metadata and both job pages'
if FIXTURE_FAIL_PAGE=2 take 1 5 qualified; then fail 'a rerun reused an assignment from a partial jobs page'; fi
[ ! -s "$GITHUB_ENV" ] && [ "$(rest_calls)" -eq 3 ] || fail 'a partial rerun snapshot wrote a decision or retried'
pass

jq '.jobs[100].id = .jobs[0].id' "$FIXTURE/jobs-2.json" > "$work/invalid-jobs"
mv -- "$work/invalid-jobs" "$FIXTURE/jobs-2.json"
if take 1 5 qualified; then fail 'a duplicated job across pages established rerun identity'; fi
[ ! -s "$GITHUB_ENV" ] && [ "$(rest_calls)" -eq 3 ] || fail 'a duplicate jobs snapshot wrote an assignment'
jobs 2 "$(collector 1 completed 1)" "$(draw 1 3 completed 1 success)" "$(draw 1 5 in_progress 2)"
jq '.jobs[0].started_at = "not-a-timestamp"' "$FIXTURE/jobs-2.json" > "$work/invalid-jobs"
mv -- "$work/invalid-jobs" "$FIXTURE/jobs-2.json"
if take 1 5 qualified; then fail 'a malformed job timestamp established a carried-over collector'; fi
[ ! -s "$GITHUB_ENV" ] || fail 'a malformed timestamp wrote an assignment'
if product none; then fail 'a malformed jobs snapshot reused an old product'; fi
[ ! -s "$GITHUB_OUTPUT" ] || fail 'a malformed jobs snapshot wrote a product'
pass

# A worst-budget plain run: four two-page collectors, their opening sample, three two-page product waiters, and
# the verdict's closing sample. It passes exactly at 16, reports 480 at 30/hour, and rejects even one request more.
rm -rf -- "$records"
export BUSTER_VECTOR_CONFIGURATIONS=none GITHUB_RUN_ATTEMPT=1
mkdir -p "$records/$p-1-assign-1-n1x3-n2x5-n3x9-n4x12" "$records/$p-1-assign-2" "$records/$p-1-assign-3" "$records/$p-1-assign-4"
ledger "$p-1-rest-collect-1" assign 3
for level in 2 3 4; do ledger "$p-1-rest-collect-$level" assign 2; done
for pair in n1x3 n2x5 n3x9 n4x12; do
    item=${pair%x*}
    candidate=${pair#*x}
    mkdir -p "$records/$p-1-draw-1-$candidate"
    record 1 "$candidate" "AMD EPYC 9V45" qualified "$records/$p-1-draw-1-$candidate/record"
    printf 'decision\ttook %s\n' "$item" >> "$records/$p-1-draw-1-$candidate/record"
    evidence 1 "$item" 1 "$candidate"
    ledger "$p-1-rest-draw-1-$candidate" take 0
    [ "$item" = n1 ] || ledger "$p-1-rest-draw-1-$candidate" product 2
done
verdict || { cat "$work/log"; fail 'a complete plain run at its request ceiling'; }
grep -Fq 'Counted **16 REST requests**' "$work/log" && grep -Fq 'Hard first-attempt ceiling: **16** (480 at 30 runs/hour).' "$work/log" || fail 'the complete run lost its counted budget or thirty-run bound'
ledger "$p-1-rest-draw-1-5" product 3
if verdict; then fail 'a plain run exceeding its request ceiling passed'; fi
grep -q 'REST request ceiling exceeded: 17 > 16' "$work/log" || fail 'the aggregate request ceiling was not enforced'
pass

# --- The native row (#2924) ---
# It draws as the vector row does, under its own prefix, so a vector row's records in the same run are none of its;
# no item of it builds a product, and every item's evidence is a compiler it built.
export BUSTER_HOST_ARCH=native BUSTER_VECTOR_CONFIGURATIONS=none GITHUB_RUN_ATTEMPT=1
vector_prefix=$p
p=native-O3
artifacts "$vector_prefix-1-assign-1-n1x4" "$p-1-assign-1-n1x3-n2x5-n3x9-n4x12"
jobs 1
take 1 3 qualified || fail "a native row's candidate that takes its item"
[ "$(setting BUSTER_VECTOR_ITEM)" = n1 ] && [ "$(setting BUSTER_VECTOR_BUILDER)" = 0 ] || fail "a native row's item 1 builds no product"
take 1 4 qualified || fail "a native candidate the vector row's assignment names"
[ ! -s "$GITHUB_ENV" ] || fail "the vector row's assignment names a native row's candidate"
if BUSTER_HOST_ARCH=x86-64 bash "$draw_script" take 1 3 qualified "$work/record" > "$work/log" 2>&1; then fail 'a row the draws have none of'; fi
rm -rf -- "$records"
mkdir -p "$records/$p-1-assign-1-n1x3-n2x5-n3x9-n4x12"
ledger "$p-1-rest-collect-1" assign 1
for pair in n1:3 n2:5 n3:9 n4:12; do
    item=${pair%%:*}
    candidate=${pair#*:}
    mkdir -p "$records/$p-1-draw-1-$candidate"
    record 1 "$candidate" "AMD EPYC 9V45" qualified "$records/$p-1-draw-1-$candidate/record"
    printf 'decision\ttook %s\n' "$item" >> "$records/$p-1-draw-1-$candidate/record"
    evidence 1 "$item" 1 "$candidate" "took $item" "built $sha"
done
verdict || { cat "$work/log"; fail "a native row whose every item built its compiler"; }
evidence 1 n3 1 9 "took n3" "installed $sha"
if verdict; then fail "a native item that installed a product passes"; fi
p=$vector_prefix
unset BUSTER_HOST_ARCH
pass

# --- The probe ---
# Built with the explicit vector target's flags from the source beside the script; whatever this CPU answers, the record
# and the step's outputs agree with it and name this attempt's records, a row's or a job's.
probe_run()
{
    : > "$GITHUB_OUTPUT"
    : > "$GITHUB_ENV"
    bash "$draw_script" probe 2 5 > "$work/log" 2>&1
}
printf 'processor\t: 0\nmodel name\t: Fixture CPU 9000\nmodel name\t: Fixture CPU 9001\n' > "$work/cpuinfo"
export VECTOR_DRAW_CPUINFO="$work/cpuinfo" GITHUB_RUN_ATTEMPT=2 BUSTER_VECTOR_CONFIGURATIONS=none
probe_run || { cat "$work/log"; fail 'the probe'; }
answer=$(output verdict)
[ "$answer" = qualified ] || [ "$answer" = unqualified ] || fail "the probe's verdict: $answer"
[ "$(sed -n 's/^probe\t//p' "$RUNNER_TEMP/vector-draw/record" | cut -d ' ' -f 1)" = "$answer" ] || fail "the record's verdict isn't the output's"
[ "$answer" != qualified ] || grep -qx "$(printf 'missing\tnone')" "$RUNNER_TEMP/vector-draw/record" || fail 'a qualified CPU that misses a feature'
grep -qx "$(printf 'level\t2')" "$RUNNER_TEMP/vector-draw/record" && grep -qx "$(printf 'candidate\t5')" "$RUNNER_TEMP/vector-draw/record" || fail "the probe's draw and candidate"
grep -qx "$(printf 'cpu\tFixture CPU 9000')" "$RUNNER_TEMP/vector-draw/record" && ! grep -q 'Fixture CPU 9001' "$RUNNER_TEMP/vector-draw/record" || fail "the probe's CPU, the first model name"
speed=$(output speed)
[ "${speed%%-t*}" = 3 ] && grep -qx "$(printf 'speed\t%s' "$speed")" "$RUNNER_TEMP/vector-draw/record" || fail "an unranked CPU's speed class: $speed"
for model in 'AMD EPYC 9V45 96-Core Processor|1' 'Intel(R) Xeon(R) 6973P-C|2' 'AMD EPYC 9V74 80-Core Processor|2' 'INTEL(R) XEON(R) PLATINUM 8573C|3'; do
    printf 'processor\t: 0\nmodel name\t: %s\n' "${model%|*}" > "$work/cpuinfo"
    probe_run || fail "the probe on a ${model%|*}"
    speed=$(output speed)
    [ "${speed%%-t*}" = "${model#*|}" ] || fail "the speed class of a ${model%|*}: $speed"
done
printf 'processor\t: 0\nmodel name\t: Fixture CPU 9000\nmodel name\t: Fixture CPU 9001\n' > "$work/cpuinfo"
[ "$(output prefix)" = vector-O3-2 ] && [ "$(output product)" = vector-product-O3-2 ] || fail "a row's probe names its attempt's records"
[ -x "$(setting BUSTER_VECTOR_PROBE)" ] || fail 'the probe a product install runs again'
[ "$answer" != qualified ] || grep -qx "$(printf 'avx512vbmi2\tyes')" "$RUNNER_TEMP/vector-draw/features" || fail "a qualified probe's answers"
[ ! -e "$RUNNER_TEMP/vector-rest/probe.tsv" ] || fail 'the probe keeps a REST ledger'
if [ "$answer" = qualified ]; then
    "$(setting BUSTER_VECTOR_PROBE)" > "$work/installed-features" || fail 'the product install ISA recheck'
    cmp "$RUNNER_TEMP/vector-draw/features" "$work/installed-features" || fail 'timing changed the product identity features'
    ! grep -q '^speed' "$work/installed-features" || fail 'the product install probe runs timing'
fi
BUSTER_DRAW_ROW=fuzz probe_run || fail "a job's probe"
[ "$(output prefix)" = fuzz-2 ] || fail "a job's probe names its own records: $(output prefix)"
if BUSTER_DRAW_ROW=x86-64 probe_run; then fail 'a job the table has none of'; fi
pass
# Whatever the CPU this fixture runs on, a stub cc builds a probe that answers as each case says: every feature, a
# feature its OS masks (a clean `no` and status 1), or a stop before any answer (an instruction the CPU lacks).
mkdir -p "$work/stub-cc"
cat > "$work/stub-cc/cc" <<'CC'
#!/usr/bin/env bash
set -euo pipefail
output=''
while [ $# -gt 0 ]; do
    if [ "$1" = -o ]; then output=$2; shift; fi
    shift
done
printf '#!/usr/bin/env bash\nif [ "${1:-}" = --speed ]; then\n%s\nelse\n%s\nfi\n' "${FIXTURE_SPEED:-exit 2}" "$FIXTURE_PROBE" > "$output"
chmod +x "$output"
CC
chmod +x "$work/stub-cc/cc"
stub_probe() { FIXTURE_PROBE=$1 PATH="$work/stub-cc:$PATH" probe_run; }
field_of() { sed -n "s/^$1\t//p" "$RUNNER_TEMP/vector-draw/record"; }
stub_probe "printf 'x86-64-v4\tyes\navx512f\tyes\n'" || fail 'a stub probe that qualifies'
[ "$(output verdict)" = qualified ] && [ "$(field_of probe)" = qualified ] && [ "$(field_of missing)" = none ] || fail 'a CPU with every feature qualifies'
[ "$(output speed)" = 3 ] && [ "$(field_of speed_ns)" = unknown ] || fail 'a failed timer changes a qualified CPU or its fallback class'
FIXTURE_SPEED="printf 'speed_sample_1_ns\t110\nspeed_sample_2_ns\t100\nspeed_sample_3_ns\t120\nspeed_rounds\t16777216\nspeed_checksum\t42\nspeed_ns\t110\n'" \
    stub_probe "printf 'x86-64-v4\tyes\navx512f\tyes\n'" || fail 'a measured stub probe'
[ "$(output speed)" = 3-t110 ] && [ "$(field_of speed_ns)" = 110 ] && [ "$(field_of speed_sample_3_ns)" = 120 ] || fail 'measured time or samples absent from the probe record'
for malformed in '' 0 -1 +1 001 1.5 nan ' 100' '100 ' $'100\t1' 2000000001 999999999999999999999999; do
    FIXTURE_SPEED="printf 'speed_ns\t$malformed\n'" stub_probe "printf 'x86-64-v4\tyes\n'" || fail 'a probe with an invalid measurement'
    [ "$(output verdict)" = qualified ] && [ "$(output speed)" = 3 ] && [ "$(field_of speed_ns)" = unknown ] || fail "a malformed measurement '$malformed' was used or lost qualification"
done
FIXTURE_SPEED="printf 'speed_ns\t110\nspeed_ns\t110\n'" stub_probe "printf 'x86-64-v4\tyes\n'" || fail 'a probe with duplicate medians'
[ "$(output speed)" = 3 ] && [ "$(field_of speed_ns)" = unknown ] || fail 'duplicate medians were accepted'
FIXTURE_SPEED="printf 'speed_ns\t110\n'; exit 2" stub_probe "printf 'x86-64-v4\tyes\n'" || fail 'a failed measured probe'
[ "$(output verdict)" = qualified ] && [ "$(output speed)" = 3 ] && [ "$(field_of speed_status)" = 2 ] || fail 'a failing measured probe supplied a time'
# A timed-out measurement remains qualified and records why no median was used. This stub avoids a real three-second
# delay, but checks that the actual command uses the bounded optional mode, with a final kill deadline.
cat > "$work/stub-cc/timeout" <<'TIMEOUT'
#!/usr/bin/env bash
set -euo pipefail
[ "$#" -eq 4 ] && [ "$1" = --kill-after=1s ] && [ "$2" = 3s ] && [ "$4" = --speed ] || exit 99
exit 124
TIMEOUT
chmod +x "$work/stub-cc/timeout"
stub_probe "printf 'x86-64-v4\tyes\n'" || fail 'a timed-out measured probe'
[ "$(output verdict)" = qualified ] && [ "$(output speed)" = 3 ] && [ "$(field_of speed_status)" = 124 ] || fail 'a timeout changed qualification or failed to record its status'
rm "$work/stub-cc/timeout"
stub_probe "printf 'x86-64-v4\tyes\navx512vbmi\tno\nxsave\tno\n'; exit 1" || fail 'a stub probe that finds features missing'
[ "$(output verdict)" = unqualified ] && [ "$(field_of probe)" = 'unqualified (status 1)' ] && [ "$(field_of missing)" = 'avx512vbmi xsave' ] || fail 'a CPU whose OS masks features'
[ "$(field_of speed_status)" = skipped ] || fail 'timing ran on an unqualified CPU'
stub_probe 'kill -ILL $$' || fail 'a stub probe that stops'
[ "$(output verdict)" = unqualified ] && [ "$(field_of probe)" = 'unqualified (status 132)' ] && [ "$(field_of missing)" = 'unknown: the probe stopped' ] || fail "a CPU that can't run the probe: $(field_of probe), $(field_of missing)"
unset VECTOR_DRAW_CPUINFO
pass

# --- A job's draws (#2924) ---
# The fuzz campaigns, one item that runs all three (#4616): its records and its jobs' names are its own, so the rows'
# beside it in the run (native-O3, vector-O3, with their own candidates' numbers) are none of its; its item sets no
# sanitizer (the job's steps do), builds no product and passes on its steps alone.
export BUSTER_DRAW_ROW=fuzz GITHUB_RUN_ATTEMPT=1
saved_prefix=$p
p=fuzz
fuzz_draw() { printf 'libFuzzer (ASan + UBSan + leaks) / Vector draw %s, candidate %s (fuzz)|%s|%s|%s' "$1" "$2" "$3" "$4" "${5:-}"; }
fuzz_collector() { printf "libFuzzer (ASan + UBSan + leaks) / Vector draw %s's assignment (fuzz)|%s|%s" "$1" "$2" "$3"; }
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-2-yes" "$p-1-probe-1-3-yes" "$p-1-probe-1-1-no" "native-O3-1-probe-1-1-yes" "vector-O3-1-probe-1-1-yes"
jobs 1
bash "$draw_script" assign 1 3 4 > "$work/log" 2>&1 || { cat "$work/log"; fail "a job's collector"; }
[ "$(output name)" = "$p-1-assign-1-f1x2" ] && [ "$(output count)" = 0 ] || fail "a job's assignment, by rank, of its own candidates: $(output name), $(output count)"
if bash "$draw_script" assign 1 2 4 > "$work/log" 2>&1; then fail "a first draw of a job's item with 2 candidates"; fi
# Two of its candidates didn't qualify, and the third ended without a verdict; the other rows' candidates 3, which
# ended too, are none of its. Only its own ends the wait at once.
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-1-no" "$p-1-probe-1-2-no" "native-O3-1-probe-1-1-yes"
jobs 1 "$(draw 1 3 completed 1 success)" "Tests on Ubuntu 26.04 (native, none, O3) / Vector draw 1, candidate 3 (Clang 23, none, O3)|completed|1|success"
bash "$draw_script" assign 1 3 4 > "$work/log" 2>&1 || fail "a job's late collector"
grep -q '::warning' "$work/log" || fail "other rows' ended candidates decided a job's draw"
[ "$(output name)" = "$p-1-assign-1" ] && [ "$(output count)" = 4 ] || fail "a job's draw without a holder: $(output name), $(output count)"
: > "$GITHUB_OUTPUT"
jobs 1 "$(fuzz_draw 1 3 completed 1 failure)" "Tests on Ubuntu 26.04 (native, none, O3) / Vector draw 1, candidate 3 (Clang 23, none, O3)|completed|1|success"
bash "$draw_script" assign 1 3 4 > "$work/log" 2>&1 || fail "a job's collector whose candidates all decided"
! grep -q '::warning' "$work/log" && [ "$(output name)" = "$p-1-assign-1" ] || fail "a job's own ended candidate decides its draw"
pass
# Another row's assignment names the same candidate: the job's own decides.
artifacts "$p-1-assign-1-f1x2" "native-O3-1-assign-1-n1x2"
take 1 2 qualified || fail "a job's candidate that takes its item"
[ "$(setting BUSTER_VECTOR_ITEM)" = f1 ] && [ "$(setting BUSTER_SHARD)" = 1 ] && [ "$(setting BUSTER_VECTOR_SHARDS)" = 1 ] || fail "a job's item"
[ "$(setting BUSTER_VECTOR_BUILDER)" = 0 ] && ! grep -q '^BUSTER_SANITIZER=' "$GITHUB_ENV" || fail "a job's item sets a sanitizer or builds a product"
[ "$(setting BUSTER_DRAW_CONFIGURATION)" = fuzz ] || fail "a job's item's configuration, which its evidence names"
grep -qx 'Vector item f1: fuzz, shard 1 of 1' "$work/log" || fail "a job's item line"
# A rerun of the failed jobs: its own collector didn't rerun, though another row's, of the same draw, did.
export GITHUB_RUN_ATTEMPT=2
jobs 2 "$(fuzz_collector 1 completed 1)" "Tests on Ubuntu 26.04 (native, none, O3) / Vector draw 1's assignment (Clang 23, none, O3)|completed|2"
take 1 2 qualified || { cat "$work/log"; fail "a job's holder that reruns"; }
[ "$(setting BUSTER_VECTOR_ITEM)" = f1 ] && grep -q "$(printf 'decision\ttook f1 again (assigned in attempt 1)')" "$work/record" || fail "a job's holder retakes its item in a rerun"
export GITHUB_RUN_ATTEMPT=1
pass
rm -rf -- "$records"
mkdir -p "$records/$p-1-assign-1"
ledger "$p-1-rest-collect-1" assign 1
job_evidence()
{
    local item=$1 level=$2 candidate=$3 suite=${4:-passed}
    mkdir -p "$records/$p-1-evidence-$item" "$records/$p-1-draw-$level-$candidate"
    record "$level" "$candidate" "AMD EPYC 9V45" qualified "$records/$p-1-draw-$level-$candidate/record"
    printf 'decision\ttook %s\n' "$item" >> "$records/$p-1-draw-$level-$candidate/record"
    cp -- "$records/$p-1-draw-$level-$candidate/record" "$records/$p-1-evidence-$item/record"
    printf 'item\t%s\nconfiguration\tfuzz\nshard\t%s\nsuite\t%s\n' "$item" "${item:1}" "$suite" >> "$records/$p-1-evidence-$item/record"
    ledger "$p-1-rest-draw-$level-$candidate" take 0
}
# A row's records in the same directory: none of the job's.
mkdir -p "$records/native-O3-1-assign-1-n1x3"
if verdict; then fail "a job's verdict without its item"; fi
grep -q 'incomplete: no qualifying CPU drawn for item(s) f1' "$work/log" || { debug; fail "a job's item without a holder"; }
mkdir -p "$records/$p-1-assign-2-f1x3"
ledger "$p-1-rest-collect-2" assign 0
job_evidence f1 2 3
verdict || { debug; fail "a job whose item passed on its holder's CPU"; }
grep -q '^## Vector row (fuzz), attempt 1' "$work/log" && grep -q '| f1 | fuzz | 1 | 2 | 3 | 1 | AMD EPYC 9V45 | none - | passed |' "$work/log" || { debug; fail "a job's verdict table"; }
job_evidence f1 2 3 failed
if verdict; then fail "a job's item whose steps failed passes"; fi
unset BUSTER_DRAW_ROW
p=$saved_prefix
pass
# The wavefront gates, one item, w1 (#5466): a job of its own, beside the fuzz campaigns' and the rows', whose records
# and assignments are its own; its item sets no sanitizer and builds no product.
export BUSTER_DRAW_ROW=wavefront BUSTER_DRAW_CONFIGURATIONS=wavefront GITHUB_RUN_ATTEMPT=1
saved_prefix=$p
p=wavefront
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-1-yes" "$p-1-probe-1-2-no" "$p-1-probe-1-3-yes" "fuzz-1-probe-1-2-yes" "vector-O3-1-probe-1-2-yes"
jobs 1
bash "$draw_script" assign 1 3 4 > "$work/log" 2>&1 || { cat "$work/log"; fail "the wavefront gates' collector"; }
[ "$(output name)" = "$p-1-assign-1-w1x1" ] && [ "$(output count)" = 0 ] || fail "the wavefront gates' assignment: $(output name), $(output count)"
if bash "$draw_script" assign 1 2 4 > "$work/log" 2>&1; then fail "a first draw of the wavefront item with 2 candidates"; fi
artifacts "$p-1-assign-1-w1x1" "fuzz-1-assign-1-f1x1"
take 1 1 qualified || { cat "$work/log"; fail "the wavefront candidate that takes its item"; }
[ "$(setting BUSTER_VECTOR_ITEM)" = w1 ] && [ "$(setting BUSTER_SHARD)" = 1 ] && [ "$(setting BUSTER_VECTOR_SHARDS)" = 1 ] || fail "the wavefront item"
[ "$(setting BUSTER_VECTOR_BUILDER)" = 0 ] && ! grep -q '^BUSTER_SANITIZER=' "$GITHUB_ENV" || fail "the wavefront item sets a sanitizer or builds a product"
[ "$(setting BUSTER_DRAW_CONFIGURATION)" = wavefront ] || fail "the wavefront item's configuration, which its evidence names"
grep -qx 'Vector item w1: wavefront, shard 1 of 1' "$work/log" || fail "the wavefront item's line"
# On runs that run the sanitizer configurations, the wavefront row holds w1, m1 and t1 (#5467): 9 candidates in draw 1,
# 3 per item, and each sanitizer item names its configuration (`memory` or `thread`).
export BUSTER_DRAW_CONFIGURATIONS='wavefront memory thread'
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-1-yes" "$p-1-probe-1-2-no" "$p-1-probe-1-4-yes" "$p-1-probe-1-7-yes" "$p-1-probe-1-9-yes" "fuzz-1-probe-1-3-yes"
jobs 1
bash "$draw_script" assign 1 9 4 > "$work/log" 2>&1 || { cat "$work/log"; fail "the wavefront sanitizer collector"; }
[ "$(output name)" = "$p-1-assign-1-w1x1-m1x4-t1x7" ] && [ "$(output count)" = 0 ] || fail "the wavefront sanitizer assignment: $(output name), $(output count)"
if bash "$draw_script" assign 1 8 4 > "$work/log" 2>&1; then fail "a first draw of the three wavefront items with 8 candidates"; fi
grep -q 'at least 3 per item (w1 m1 t1)' "$work/log" || fail "the wavefront sanitizer refused draw unexplained"
artifacts "$p-1-assign-1-w1x1-m1x4-t1x7"
take 1 4 qualified || { cat "$work/log"; fail "the wavefront MSan candidate that takes m1"; }
[ "$(setting BUSTER_VECTOR_ITEM)" = m1 ] && [ "$(setting BUSTER_SHARD)" = 1 ] && [ "$(setting BUSTER_VECTOR_SHARDS)" = 1 ] || fail "the wavefront MSan item"
[ "$(setting BUSTER_VECTOR_BUILDER)" = 0 ] && [ "$(setting BUSTER_DRAW_CONFIGURATION)" = memory ] || fail "the wavefront MSan item's configuration"
grep -qx 'Vector item m1: memory, shard 1 of 1' "$work/log" || fail "the wavefront MSan item's line"
take 1 7 qualified || { cat "$work/log"; fail "the wavefront TSan candidate that takes t1"; }
[ "$(setting BUSTER_VECTOR_ITEM)" = t1 ] && [ "$(setting BUSTER_DRAW_CONFIGURATION)" = thread ] || fail "the wavefront TSan item's configuration"
grep -qx 'Vector item t1: thread, shard 1 of 1' "$work/log" || fail "the wavefront TSan item's line"
if BUSTER_DRAW_CONFIGURATIONS='wavefront address' bash "$draw_script" assign 1 3 4 > "$work/log" 2>&1; then fail "an unknown wavefront configuration list was accepted"; fi
unset BUSTER_DRAW_ROW BUSTER_DRAW_CONFIGURATIONS
p=$saved_prefix
pass
# The build's regressions, three items, each a shard of build_regression.c's checks (#4618): 9 candidates in the first
# draw, 3 per item, and each item's take names its shard of the 3, which build-regression's --shard reads.
export BUSTER_DRAW_ROW=regressions
saved_prefix=$p
p=regressions
: > "$GITHUB_OUTPUT"
artifacts "$p-1-probe-1-1-yes" "$p-1-probe-1-2-no" "$p-1-probe-1-4-yes" "$p-1-probe-1-7-yes" "$p-1-probe-1-9-yes" "fuzz-1-probe-1-3-yes"
jobs 1
bash "$draw_script" assign 1 9 4 > "$work/log" 2>&1 || { cat "$work/log"; fail "the regressions' collector"; }
[ "$(output name)" = "$p-1-assign-1-r1x1-r2x4-r3x7" ] && [ "$(output count)" = 0 ] || fail "the regressions' three items, by rank: $(output name), $(output count)"
if bash "$draw_script" assign 1 8 4 > "$work/log" 2>&1; then fail "a first draw of the regressions' three items with 8 candidates"; fi
grep -q 'at least 3 per item (r1 r2 r3)' "$work/log" || fail "the regressions' refused draw unexplained"
artifacts "$p-1-assign-1-r1x1-r2x4-r3x7"
take 1 4 qualified || { cat "$work/log"; fail "a regressions candidate that takes its item"; }
[ "$(setting BUSTER_VECTOR_ITEM)" = r2 ] && [ "$(setting BUSTER_SHARD)" = 2 ] && [ "$(setting BUSTER_VECTOR_SHARDS)" = 3 ] || fail "a regressions item's shard of the three"
[ "$(setting BUSTER_VECTOR_BUILDER)" = 0 ] && [ "$(setting BUSTER_DRAW_CONFIGURATION)" = regressions ] || fail "a regressions item builds a product or names another configuration"
grep -qx 'Vector item r2: regressions, shard 2 of 3' "$work/log" || fail "a regressions item's line"
unset BUSTER_DRAW_ROW
p=$saved_prefix
pass

# --- The verdict's wait for the listing ---
# The verdict job starts as the last draw's job ends, sooner than the run's listing names that job's last uploads: it
# waits (settle) until the listing names every ledger the verdict requires of what it lists, this attempt's, a
# candidate's for its draw's record and a collector's for its assignment. It lists through the runtime, never REST, and
# keeps no ledger. Past its limit it warns and lets the verdict fail what's missing.
settle_run() { reset_calls; bash "$draw_script" settle > "$work/log" 2>&1; }
listings() { cat "$FIXTURE/artifact-calls"; }
export GITHUB_RUN_ATTEMPT=1 BUSTER_VECTOR_CONFIGURATIONS=none
complete=("$p-1-probe-1-3-yes" "$p-1-probe-1-4-no" "$p-1-assign-1-n1x3" "$p-1-rest-collect-1" "$p-1-assign-2" "$p-1-rest-collect-2"
    "$p-1-draw-1-3" "$p-1-rest-draw-1-3" "$p-1-draw-1-4" "$p-1-rest-draw-1-4" "$p-1-evidence-n1" "$products-1-none-$sha")
artifacts "${complete[@]}"
rm -f -- "$RUNNER_TEMP/vector-rest/settle.tsv"
settle_run || { debug; fail 'a complete listing'; }
[ "$(listings)" -eq 1 ] && [ "$(rest_calls)" -eq 0 ] && [ ! -e "$RUNNER_TEMP/vector-rest/settle.tsv" ] || fail 'a complete listing waits, asks REST or keeps a ledger'
pass
for late in "$p-1-rest-draw-1-3" "$p-1-rest-collect-2" "$p-1-rest-draw-1-4 $p-1-rest-collect-1"; do
    FIXTURE_LATE=$late FIXTURE_LATE_LISTINGS=2 settle_run || { debug; fail "a listing that names $late late"; }
    [ "$(listings)" -eq 3 ] && grep -q 'requires after [0-9]* s (3 listings)' "$work/log" || { debug; fail "the wait for $late"; }
done
# Failed listings are retried, as a draw's are.
FIXTURE_ARTIFACT_FAILURES=2 settle_run && [ "$(listings)" -eq 3 ] || { debug; fail 'a wait through failed listings'; }
pass
# A ledger never listed, or no listing at all: a warning past the limit, and the verdict decides.
FIXTURE_LATE="$p-1-rest-draw-1-3" FIXTURE_LATE_LISTINGS=1000000 VECTOR_DRAW_SERVED_LIMIT=1 settle_run || { debug; fail 'a wait past its limit fails'; }
grep -q "::warning title=Vector draw::after 1 s ([0-9]* listings), the run's listing still lacks $p-1-rest-draw-1-3; the verdict" "$work/log" || { debug; fail 'a missing ledger past the limit unnamed'; }
FIXTURE_ARTIFACT_FAIL=1 VECTOR_DRAW_SERVED_LIMIT=1 settle_run || { debug; fail 'a wait without a listing fails'; }
grep -q "::warning title=Vector draw::no listing of the run's artifacts succeeded" "$work/log" || { debug; fail 'a wait without a listing unexplained'; }
pass
# Only this attempt's records, of this row: an earlier attempt's and another row's ledgers aren't the verdict's to ask.
artifacts "${complete[@]}" "native-O3-1-draw-1-5" "native-O3-1-assign-1-n1x5" "fuzz-1-draw-1-1"
settle_run && [ "$(listings)" -eq 1 ] || { debug; fail "another row's record waited for"; }
artifacts "${complete[@]}" "$p-1-draw-1-7" "$p-2-draw-2-6" "$p-2-rest-draw-2-6"
GITHUB_RUN_ATTEMPT=2 settle_run && [ "$(listings)" -eq 1 ] || { debug; fail "a rerun waited for an earlier attempt's ledgers"; }
FIXTURE_LATE="$p-2-rest-draw-2-6" FIXTURE_LATE_LISTINGS=1 GITHUB_RUN_ATTEMPT=2 settle_run && [ "$(listings)" -eq 2 ] || { debug; fail "a rerun's own ledger not waited for"; }
if bash "$draw_script" settle extra > "$work/log" 2>&1; then fail 'settle with an argument'; fi
pass
# The merge-queue verdict that failed for it (run 45359486404, 2026-11-24): the fuzz row's listing named 31 of its 32
# records, all but the ledger of candidate 1, the last job to end.
fuzz=(fuzz-1-assign-1-f1x1-f2x3-f3x4 fuzz-1-rest-collect-1 fuzz-1-evidence-f1 fuzz-1-evidence-f2 fuzz-1-evidence-f3)
for candidate in 1 2 3 4 5 6 7 8 9; do
    fuzz+=("fuzz-1-draw-1-$candidate" "fuzz-1-rest-draw-1-$candidate" "fuzz-1-probe-1-$candidate-$([ $((candidate % 2)) -eq 1 ] && echo yes || echo no)")
done
artifacts "${fuzz[@]}"
BUSTER_DRAW_ROW=fuzz FIXTURE_LATE=fuzz-1-rest-draw-1-1 FIXTURE_LATE_LISTINGS=1 settle_run && [ "$(listings)" -eq 2 ] || { debug; fail "the fuzz row's late ledger"; }
grep -q 'requires after [0-9]* s (2 listings)' "$work/log" || { debug; fail "the fuzz row's wait unreported"; }
pass

printf 'vector-draw fixture: %s checks passed\n' "$checks"
