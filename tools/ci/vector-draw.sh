#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# The vector row's draws (#2033; docs/ci.md, "The vector row"): which hosted candidate runs which item, decided by one
# job per draw, the collector, by rank; and the one product that each configuration's items share (#2032). Artifacts'
# names carry every fact, so that a job reads them all with one listing of the run's artifacts, and nothing needs write
# access but the run's own artifacts:
#
#   PREFIX-ATTEMPT-probe-LEVEL-CANDIDATE-yesK-tN|no a candidate's probe verdict, which it publishes first, K its CPU's
#                                                  speed class (vector_speed), N its speed probe's median nanoseconds;
#                                                  yesK without a measurement and the older yes remain qualified
#   PREFIX-ATTEMPT-assign-LEVEL[-ITEMxCANDIDATE]... the collector's assignment of the draw's items, the only one
#   PREFIX-ATTEMPT-draw-LEVEL-CANDIDATE            a candidate's record: its CPU, probe verdict and decision
#   PREFIX-ATTEMPT-evidence-ITEM                   an item's passing execution: the record, and its build's and run's
#   vector-product-OOPTIMIZATION-ATTEMPT-CONFIGURATION-SHA256
#                                                  a configuration's compiler, which its item 1's holder builds once
#                                                  and publishes, packed by tools/ci/hosted-product.sh, with the
#                                                  archive's SHA-256; the configuration's other items install it
#
# PREFIX is ROW-OOPTIMIZATION, ROW the row's host architecture (BUSTER_HOST_ARCH): `vector`, the explicit vector target,
# or `native`, the native plain row, which draws AVX-512 CPUs too (#2924) and whose every item builds its own compiler
# for the CPU it drew, so it has no product. A job that needs an AVX-512 CPU and isn't a row (the build's regressions,
# the self-host bootstrap, Tier 1's problem interchange, the fuzz campaigns, SQLite's full suite; #2924) draws the
# same way, through .github/workflows/drawn.yml: its PREFIX is BUSTER_DRAW_ROW, the job's name in the table below, and
# its items are the job's (one, the fuzz campaigns' too since #4616; the build's regressions three, its shards since
# #4618), which run its own steps. The row is one pool of items across its configurations (its sanitizers,
# BUSTER_VECTOR_CONFIGURATIONS, whose initials differ): an item is a configuration's initial and one of its shards, `m2`
# for memory's shard 2 of its items' count. BUSTER_VECTOR_ITEMS lists every item the costliest first, and the row's
# items are those of its configurations, in that order. Artifact names are not claims: of 16 jobs that upload one name
# at once, all 16 succeed (vector-claim-race.yml's control round, 2026-11-11). So no candidate claims anything; the
# collector, one job, decides. Run with the row's settings in the environment (BUSTER_VECTOR_CONFIGURATIONS,
# BUSTER_VECTOR_ITEMS, BUSTER_SANITIZER_OPTIMIZATION) and the job's GITHUB_* variables, GH_TOKEN with `actions: read`:
#
#   vector-draw.sh probe LEVEL CANDIDATE
#       Candidate CANDIDATE of draw LEVEL, first: whether its CPU and OS enable everything the explicit vector target
#       uses (tools/ci/vector-probe.c), its record and the step's outputs (`verdict`, `prefix`, `product`).
#   vector-draw.sh assign LEVEL CANDIDATES NEXT
#       The collector of draw LEVEL, whose CANDIDATES candidates it waits for: until as many have qualified as items
#       are missing, or every candidate has published its verdict or ended, at most 25 minutes. The qualifying
#       candidates by measured health, model class and number get the missing items, the costliest first. Writes the assignment's
#       artifact name (`name`), and the next draw's size, NEXT candidates per item still missing (`count`,
#       `candidates`), to GITHUB_OUTPUT, and the assignment's table to RUNNER_TEMP/vector-assignment. The first draw
#       has at least 3 candidates per item (the row's 3; the race fixture's 4).
#   vector-draw.sh take LEVEL CANDIDATE VERDICT RECORD
#       A candidate, after its probe (VERDICT `qualified` or not) and its verdict's artifact: the item its draw's
#       collector assigned it, or nothing (a redraw). The item's settings go to GITHUB_ENV: BUSTER_VECTOR_ITEM, its
#       configuration as BUSTER_SANITIZER (a job's as BUSTER_DRAW_CONFIGURATION), its shard as BUSTER_SHARD of
#       BUSTER_VECTOR_SHARDS, and whether it builds the configuration's product (BUSTER_VECTOR_BUILDER, 1 for a vector
#       row's shard 1). Appends its decision to RECORD.
#       In a rerun of failed jobs, whose collectors don't run again, a candidate that held an item retakes it, and
#       fails, as no test does, if its new runner doesn't qualify: rerunning the failed jobs draws again.
#   vector-draw.sh product CONFIGURATION
#       An item other than its configuration's first, after its setup: waits for the product that the holder of the
#       configuration's item 1 publishes (in the attempt that holder last ran in), confirms that the download's own
#       lookup serves it (#3301), and writes its artifact's name and SHA-256 to GITHUB_OUTPUT (`name`, `digest`).
#       Polls every 10 s. Fails, without waiting further, when no candidate
#       can hold item 1 any more, when its holder ended without one, or when the attempt has two; at most 90 minutes.
#   vector-draw.sh settle
#       The verdict job's wait, before its download: until the run's listing, the one the download makes, names every
#       request ledger the verdict requires of the records it lists, this attempt's: a candidate's for its draw's
#       record, a collector's for its assignment. A ledger is its job's last upload, and the verdict starts as the
#       last job ends, sooner than the listing names what that job uploaded: on 2026-11-24 a merge-queue verdict listed
#       31 of the fuzz row's 32 records 6 s after the last candidate had begun uploading its ledger, and failed for
#       the one it missed. Lists every 2 s, at most 180 s; past that it warns, and the verdict fails what's missing.
#   vector-draw.sh verdict RECORDS
#       The row's verdict over the downloaded artifacts (a directory per artifact): exactly one passing qualified
#       execution of each item, by the candidate its latest assignment names, the configuration's item 1 with the
#       product it built and the others with one they installed. An item no candidate held fails it as incomplete,
#       which no test caused.
set -euo pipefail
shopt -s inherit_errexit

attempt=${GITHUB_RUN_ATTEMPT:?}
# The row: a hosted correctness row's, or a job's that draws AVX-512 runners as they do (BUSTER_DRAW_ROW; #2924,
# .github/workflows/drawn.yml), whose configuration and items this table names, its items the costliest first. A job
# row's prefix and name are the job's, distinct from every other row's that can run beside it: the collectors and
# candidates find their own jobs by the name's row. Its item's settings are its job's own, not a sanitizer's.
draw_row=${BUSTER_DRAW_ROW:-}
if [ -n "$draw_row" ]; then
    case "$draw_row" in
        regressions) configurations=(regressions) every_item=(r1 r2 r3) ;;
        bootstrap) configurations=(bootstrap) every_item=(b1) ;;
        fuzz) configurations=(fuzz) every_item=(f1) ;;
        sqlite-full) configurations=(sqlite) every_item=(s1) ;;
        *) printf 'vector-draw: BUSTER_DRAW_ROW=%s is no drawn job\n' "$draw_row" >&2; exit 1 ;;
    esac
    row_arch=job
    prefix=$draw_row
    row="($draw_row)"
else
    optimization=${BUSTER_SANITIZER_OPTIMIZATION:?}
    row_arch=${BUSTER_HOST_ARCH:-vector}
    case "$row_arch" in vector | native) ;; *) printf 'vector-draw: BUSTER_HOST_ARCH=%s draws no row\n' "$row_arch" >&2; exit 1 ;; esac
    prefix="$row_arch-O$optimization"
    read -r -a configurations <<< "${BUSTER_VECTOR_CONFIGURATIONS:?}"
    read -r -a every_item <<< "${BUSTER_VECTOR_ITEMS:?}"
    row="(Clang 23, ${configurations[*]}, O$optimization)"
fi
product_prefix="vector-product-O${optimization:-}"
# The interval between polls, and how long a collector waits for its candidates, a candidate for its collector and an
# item for its configuration's product. The draws the row unrolls (draw-1 to draw-4).
# Artifact polling uses the same-run Results service, as upload/download-artifact do, not the repository REST quota
# (#2309). The few job-state reads below have a fixed request allowance, including every page and failed request.
# A failed artifact listing doubles the pause, up to poll_limit, until a listing succeeds again.
poll=${VECTOR_DRAW_POLL:-15}
poll_limit=${VECTOR_DRAW_POLL_LIMIT:-60}

# The pause after a listing that succeeded ($1 = 0) or failed: $poll, or the last pause doubled, at most $poll_limit.
pause=$poll
next_pause()
{
    if [ "$1" -eq 0 ]; then
        pause=$poll
    else
        pause=$((pause * 2))
        [ "$pause" -le "$poll_limit" ] || pause=$poll_limit
        [ "$pause" -ge "$poll" ] || pause=$poll
    fi
}
collect_limit=${VECTOR_DRAW_COLLECT_LIMIT:-1500}
take_limit=${VECTOR_DRAW_TAKE_LIMIT:-1800}
product_limit=${VECTOR_DRAW_PRODUCT_LIMIT:-5400}
# An item polls for its product every 4 s: it waits minutes for a build, and every second between the publication and
# its next poll is on the run's longest path, where the sanitizer rows' items wait (#2658: 30s -> 10s -> 4s).
# The listing is the artifact service's, not the REST quota. A failed listing backs off as a draw's does.
product_poll=${VECTOR_DRAW_PRODUCT_POLL:-4}
# Once the listing names the product: how often and how long its download's lookup is asked until it serves it; and
# how often and how long the verdict's wait lists the run's artifacts until they name the ledgers it requires (settle).
served_poll=${VECTOR_DRAW_SERVED_POLL:-2}
served_limit=${VECTOR_DRAW_SERVED_LIMIT:-180}
levels=${VECTOR_DRAW_LEVELS:-4}

# On standard error, which the runner reads workflow commands from too.
die()
{
    printf '::error title=Vector draw::%s\n' "$*" >&2
    exit 1
}

summary()
{
    printf 'vector-draw: %s\n' "$*"
    if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
        printf -- '- %s\n' "$*" >> "$GITHUB_STEP_SUMMARY"
    fi
}

# REST accounting must survive command substitutions and pipelines. Each command has a private, persisted ledger;
# the workflow uploads its TSV even after failure, and the verdict totals this attempt's ledgers. First attempts:
# four collectors * two job pages + three PR product waiters * two pages + two quota samples = at most 16 requests.
# No candidate reads jobs on attempt 1. Reruns need job identity; they get six requests per invocation, never an
# unbounded poll. Failure to establish that identity is fatal, not permission to reuse an earlier assignment/product.
rest_command=${1:-invalid}
rest_directory="${RUNNER_TEMP:?}/vector-rest"
mkdir -p "$rest_directory"
rest_ledger="$rest_directory/$rest_command.tsv"
rest_state="$rest_directory/.$rest_command-state"
rest_budget=2
if [ "$attempt" -gt 1 ]; then rest_budget=6; fi
if [ "$rest_command" = take ] && [ "$attempt" -eq 1 ]; then rest_budget=0; fi
if [ "$rest_command" = assign ] && [ "${2:-}" = 1 ]; then rest_budget=$((rest_budget + 1)); fi
if [ "$rest_command" = verdict ]; then rest_budget=1; fi
# The probe makes no request and keeps no ledger: it runs before the candidate has anything to account for. Nor does
# the verdict's wait for the listing (settle), which only lists artifacts.
rest_ledgered=1
case "$rest_command" in probe | settle) rest_ledgered=0 ;; esac
if [ "$rest_ledgered" -eq 1 ]; then
    printf 'request\tstatus\tremaining\treset\tendpoint\n' > "$rest_ledger"
    printf '0 -1 0\n' > "$rest_state"
fi
rest_reserve=100

# One charged REST request. No --paginate or implicit retry: callers charge pages separately, discard partial
# snapshots, and never retry past their allowance. Header observations describe the repository's shared quota,
# whereas the ledger counts this command's own requests, including HTTP/transport failures.
rest_get()
{
    local endpoint=$1 count remaining reset now raw status result=0 body
    read -r count remaining reset < "$rest_state"
    now=$(date +%s)
    if [ "$count" -ge "$rest_budget" ]; then
        printf 'vector-draw: REST allowance exhausted (%s requests); no further job reads.\n' "$rest_budget" >&2
        return 1
    fi
    if [ "$remaining" -ge 0 ] && [ "$remaining" -le "$rest_reserve" ] && [ "$now" -lt "$reset" ]; then
        printf 'vector-draw: preserving the REST reserve (%s remaining, reset %s).\n' "$remaining" "$reset" >&2
        return 1
    fi
    count=$((count + 1))
    # If no trustworthy headers come back, stop further reads in this invocation.
    printf '%s 0 9223372036854775807\n' "$count" > "$rest_state"
    raw=$(mktemp "$rest_directory/.response.XXXXXX")
    gh api --include -H 'Accept: application/vnd.github+json' "$endpoint" > "$raw" || result=$?
    status=$(awk '/^HTTP\// { gsub("\r", "", $2); print $2; exit }' "$raw")
    remaining=$(awk 'tolower($1) == "x-ratelimit-remaining:" { gsub("\r", "", $2); print $2; exit }' "$raw")
    reset=$(awk 'tolower($1) == "x-ratelimit-reset:" { gsub("\r", "", $2); print $2; exit }' "$raw")
    printf '%s\t%s\t%s\t%s\t%s\n' "$count" "${status:-unknown}" "${remaining:-unknown}" "${reset:-unknown}" "$endpoint" >> "$rest_ledger"
    if [[ "$remaining" =~ ^[0-9]+$ && "$reset" =~ ^[0-9]+$ ]]; then
        printf '%s %s %s\n' "$count" "$remaining" "$reset" > "$rest_state"
    else
        result=1
        printf 'vector-draw: REST response lacks valid quota headers; refusing further reads.\n' >&2
    fi
    body=$(awk 'body { print } /^\r?$/ { body=1 }' "$raw")
    rm -f -- "$raw"
    if [ "$result" -ne 0 ] || [[ ! "$status" =~ ^2[0-9][0-9]$ ]]; then return 1; fi
    printf '%s\n' "$body"
}

rest_summary()
{
    local count remaining reset
    read -r count remaining reset < "$rest_state"
    summary "REST $rest_command: $count/$rest_budget requests; last shared remaining=$remaining, reset=$reset"
}
if [ "$rest_ledgered" -eq 1 ]; then
    trap 'rest_summary >&2' EXIT
fi

# A full jobs snapshot or nothing. A list exceeding this invocation's remaining page allowance is optional on an
# initial draw, but cannot establish rerun identity. A changing or malformed total likewise cannot prove absence.
jobs_snapshot()
{
    local page=1 response total=-1 expected size combined='[]'
    while true; do
        response=$(rest_get "repos/${GITHUB_REPOSITORY:?}/actions/runs/${GITHUB_RUN_ID:?}/attempts/$attempt/jobs?per_page=100&page=$page") || return 1
        jq -e --argjson attempt "$attempt" '(.total_count | type == "number") and (.total_count >= 0) and (.total_count == (.total_count | floor)) and
            (.jobs | type == "array") and (.jobs | length <= 100) and
            all(.jobs[]; (.id | type == "number") and (.id > 0) and (.id == (.id | floor)) and
                (.name | type == "string") and (.name | length > 0) and (.name | test("[\\r\\n\\t]") | not) and
                (.status | type == "string") and (.status | IN("queued", "waiting", "pending", "requested", "in_progress", "completed")) and
                (.run_attempt | type == "number") and (.run_attempt >= 1) and (.run_attempt <= $attempt) and (.run_attempt == (.run_attempt | floor)) and
                (.conclusion == null or (.conclusion | type == "string")) and
                ((.started_at == null and .status != "completed") or
                 ((.started_at | type == "string") and (.started_at | test("^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9:]{8}Z$")))))' <<< "$response" > /dev/null || return 1
        expected=$(jq -r '.total_count' <<< "$response")
        if [ "$total" -ge 0 ] && [ "$total" -ne "$expected" ]; then return 1; fi
        total=$expected
        size=$(jq '.jobs | length' <<< "$response")
        combined=$(jq -cs '.[0] + .[1].jobs' <(printf '%s\n' "$combined") <(printf '%s\n' "$response")) || return 1
        if [ "$(jq length <<< "$combined")" -eq "$total" ]; then break; fi
        [ "$size" -eq 100 ] && [ "$(jq length <<< "$combined")" -lt "$total" ] || return 1
        page=$((page + 1))
    done
    jq -e 'length == (map(.id) | unique | length)' <<< "$combined" > /dev/null || return 1
    jq -c '{jobs: .}' <<< "$combined"
}

# The configuration whose initial item $1 has.
item_configuration()
{
    local configuration
    for configuration in "${configurations[@]}"; do
        if [ "${configuration:0:1}" = "${1:0:1}" ]; then
            printf '%s\n' "$configuration"
        fi
    done
}

# The row's items, the costliest first: those of BUSTER_VECTOR_ITEMS whose initial is one of its configurations'. Each
# configuration's are its shards 1 to N, each once.
items=()
initials=''
for configuration in "${configurations[@]}"; do
    [[ "$configuration" =~ ^[a-z]+$ ]] || die "a configuration that isn't a name: '$configuration'"
    [[ "$initials" != *"${configuration:0:1}"* ]] || die "two configurations with the initial ${configuration:0:1}: ${configurations[*]}"
    initials+=${configuration:0:1}
done
for item in "${every_item[@]}"; do
    [[ "$item" =~ ^[a-z][1-9][0-9]*$ ]] || die "an item that isn't a configuration's initial and a shard: '$item'"
    if [ -n "$(item_configuration "$item")" ]; then
        items+=("$item")
    fi
done
[ "${#items[@]}" -gt 0 ] || die "no item of the configurations ${configurations[*]} in '${every_item[*]}'"
for configuration in "${configurations[@]}"; do
    count=0
    for item in "${items[@]}"; do
        [ "${item:0:1}" != "${configuration:0:1}" ] || count=$((count + 1))
    done
    for ((shard = 1; shard <= count; shard += 1)); do
        [ "$(printf '%s\n' "${items[@]}" | grep -cx "${configuration:0:1}$shard")" -eq 1 ] ||
            die "the items of $configuration aren't its shards 1 to $count, each once: ${items[*]}"
    done
done

# Item $1's shard count: its configuration's items.
item_shards()
{
    local item count=0
    for item in "${items[@]}"; do
        [ "${item:0:1}" != "${1:0:1}" ] || count=$((count + 1))
    done
    printf '%s\n' "$count"
}

# The run's artifacts' names, every attempt's; nothing (a failed listing, which the caller retries) on failure.
artifact_names()
{
    "${VECTOR_ARTIFACT_NODE:?run through the vector-runtime action}" "${VECTOR_ARTIFACT_HELPER:?}" list
}

# The pairs `ITEM CANDIDATE` of attempt $2's assignment of draw $3 in the names $1, a line each; status 1 without one.
# Two assignments of one draw in one attempt can't be: one collector uploads it once.
assignment()
{
    local names=$1 at=$2 level=$3 found pair
    found=$(grep -E "^$prefix-$at-assign-$level(-[a-z][0-9]+x[0-9]+)*\$" <<< "$names" || true)
    [ -n "$found" ] || return 1
    [ "$(wc -l <<< "$found")" -eq 1 ] || die "attempt $at has $(wc -l <<< "$found") assignments of draw $level"
    for pair in $(tr '-' ' ' <<< "${found#"$prefix-$at-assign-$level"}"); do
        printf '%s %s\n' "${pair%x*}" "${pair#*x}"
    done
}

# The latest attempt, up to this one, whose collectors ran, in the names $1 (a directory's entries or the run's
# artifacts): its assignments stand, and later attempts (reruns of failed jobs) only rerun their holders. 0 for none.
assigning_attempt()
{
    local name at latest=0
    while IFS= read -r name; do
        at=${name#"$prefix"-}
        at=${at%%-*}
        if [[ "$name" == "$prefix"-*-assign-1* && "$at" =~ ^[0-9]+$ ]] && [ "$at" -gt "$latest" ] && [ "$at" -le "$attempt" ]; then
            latest=$at
        fi
    done <<< "$1"
    printf '%s\n' "$latest"
}

# This attempt's jobs, `RUN_ATTEMPT STATUS CONCLUSION NAME` each (tab-separated, `none` for a job not yet concluded):
# those it reran with its number, the others with `earlier`. The API lists a job the attempt didn't rerun with the
# attempt's number too, and only its start, before the attempt's, tells it apart (collector_runs, #2276).
attempt_jobs()
{
    local start='0' response
    if [ "$attempt" -gt 1 ]; then
        response=$(rest_get "repos/${GITHUB_REPOSITORY:?}/actions/runs/${GITHUB_RUN_ID:?}/attempts/$attempt") || return 1
        start=$(jq -r '.run_started_at' <<< "$response") || return 1
        [[ "$start" =~ ^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9:]{8}Z$ ]] || return 1
    fi
    response=$(jobs_snapshot) || return 1
    jq -r ".jobs[] | \"\\(if (.started_at // \"9\") >= \"$start\" then .run_attempt else \"earlier\" end)\\t\\(.status)\\t\\(if (.conclusion // \"\") == \"\" then \"none\" else .conclusion end)\\t\\(.name)\"" <<< "$response"
}

# Whether draw $1's collector runs in this attempt: always in the first; in a later one, only when the attempt reran
# every job, not the failed ones alone. A job the attempt didn't rerun lists in it too, with the attempt's number but
# its own start, before the attempt's (run 43048124249's attempt 2, 2026-11-11).
collector_runs()
{
    local level=$1 jobs run_attempt status conclusion name found=''
    [ "$attempt" -gt 1 ] || return 0
    jobs=$(attempt_jobs) || return 2
    while IFS=$'\t' read -r run_attempt status conclusion name; do
        if [ "$name" = "Vector draw $level's assignment $row" ] || [[ "$name" == *" / Vector draw $level's assignment $row" ]]; then
            [ -z "$found" ] || return 2
            found=$run_attempt
        fi
    done <<< "$jobs"
    [ -n "$found" ] || return 2
    if [ "$found" = "$attempt" ]; then return 0; fi
    if [ "$found" = earlier ]; then return 1; fi
    return 2
}

# The numbers of draw $1's candidates in the jobs of this attempt that have ended (a candidate that couldn't publish its
# verdict still decides nothing).
ended_candidates()
{
    local level=$1 response
    response=$(jobs_snapshot) || return 1
    jq -r '.jobs[] | select(.status == "completed") | .name' <<< "$response" |
        sed -n "s/.*Vector draw $level, candidate \([0-9][0-9]*\) ${row//[()]/[()]}\$/\1/p"
}

# This draw's probe facts: candidate, ISA qualification, model class and median nanoseconds (0 means unknown).
# Timing never qualifies a CPU or excludes a qualified one. Keep legacy verdicts, and treat malformed times as
# unknown. The two-second bound is the C probe's deadline; canonical integers below it are exact in awk arithmetic.
# Duplicate artifacts count once; contradictory ISA answers fail closed, and contradictory times become unknown.
probe_facts()
{
    local names=$1 level=$2
    sed -nE "s/^$prefix-$attempt-probe-$level-([0-9]+)-(no|yes|yes[1-9](-t.*)?)\$/\1 \2/p" <<< "$names" |
        awk '{
            candidate = $1; verdict = substr($0, length(candidate) + 2); qualified = verdict != "no";
            model = verdict ~ /^yes[1-9]/ ? substr(verdict, 4, 1) + 0 : 9;
            ns = verdict ~ /^yes[1-9]-t/ ? substr(verdict, 7) : "";
            ns = ns ~ /^[1-9][0-9]*$/ && length(ns) <= 10 && ns + 0 <= 2000000000 ? ns + 0 : 0;
            if (candidate in qualifies) {
                qualifies[candidate] = qualifies[candidate] && qualified;
                if (model > classes[candidate]) classes[candidate] = model;
                if (ns != times[candidate]) times[candidate] = 0;
            } else {
                qualifies[candidate] = qualified;
                classes[candidate] = model;
                times[candidate] = ns;
            }
        }
        END {
            for (candidate in qualifies)
                printf "%s %d %d %.0f\n", candidate, qualifies[candidate], classes[candidate], times[candidate];
        }' | sort -k1,1n
}

assign()
{
    local level=$1 candidates=$2 next=$3 start=$SECONDS polls=0 names k item pair taken decided count i list='' name
    local jobs_read=0 ended='' complete assignments facts fastest ranked delay
    local -a missing qualified pairs early=()
    if (( poll >= 15 )); then
        early=(3 3 5 5 10)
    fi
    [[ "$level" =~ ^[1-9]$ && "$candidates" =~ ^[0-9]+$ && "$next" =~ ^[0-9]+$ ]] || die "assign: bad arguments: $*"
    [ "$level" -ne 1 ] || [ "$candidates" -ge $((3 * ${#items[@]})) ] ||
        die "the first draw has $candidates candidates for ${#items[@]} items: at least 3 per item (${items[*]})"
    : "${GITHUB_OUTPUT:?}" "${RUNNER_TEMP:?}"
    if [ "$level" -eq 1 ]; then
        # A charged, recorded quota observation before the draw. Failure cannot stop artifact-only progress.
        rest_get "repos/${GITHUB_REPOSITORY:?}/actions/runs/${GITHUB_RUN_ID:?}/attempts/$attempt" > /dev/null || true
    fi
    while true; do
        polls=$((polls + 1))
        if names=$(artifact_names); then
            next_pause 0
        else
            early=()
            next_pause 1
            [ $((SECONDS - start)) -lt "$collect_limit" ] || die "draw $level: no complete artifact listing before the deadline; no assignment published"
            sleep "$pause"
            continue
        fi
        # The items no earlier draw of this attempt assigned, the costliest first.
        taken=''
        complete=1
        for ((k = 1; k < level; k += 1)); do
            if assignments=$(assignment "$names" "$attempt" "$k"); then
                taken+=" $(cut -d ' ' -f 1 <<< "$assignments" | tr '\n' ' ')"
            else
                complete=0
            fi
        done
        if [ "$complete" -ne 1 ]; then
            [ $((SECONDS - start)) -lt "$collect_limit" ] || die "draw $level: an earlier assignment is missing or ambiguous; no assignment published"
            delay=$pause
            if (( ${#early[@]} )); then
                delay=${early[0]}
                early=("${early[@]:1}")
            fi
            sleep "$delay"
            continue
        fi
        missing=()
        for item in "${items[@]}"; do
            if ! grep -qw -- "$item" <<< "$taken"; then
                missing+=("$item")
            fi
        done
        facts=$(probe_facts "$names" "$level")
        fastest=$(awk '$2 == 1 && $4 > 0 && (fastest == 0 || $4 < fastest) { fastest = $4 } END { printf "%.0f\n", fastest }' <<< "$facts")
        # A short arithmetic loop detects conspicuous degradation, not compiler throughput: preserve the measured
        # model preference among normal runners. More than twice this draw's fastest median goes after them;
        # unavailable measurements go last. Every qualified CPU stays eligible, with the old class/number ties.
        ranked=$(awk -v fastest="$fastest" '$2 == 1 {
            group = $4 == 0 ? 2 : $4 > 2 * fastest ? 1 : 0;
            printf "%d %d %s %.0f\n", group, $3, $1, $4;
        }' <<< "$facts" | sort -k1,1n -k2,2n -k3,3n)
        mapfile -t qualified < <(awk 'NF == 4 { print $3 }' <<< "$ranked")
        decided=$(awk 'NF == 4 { count += 1 } END { print count + 0 }' <<< "$facts")
        if [ "${#qualified[@]}" -ge "${#missing[@]}" ] || [ "$decided" -ge "$candidates" ]; then
            break
        fi
        # Only one optional jobs snapshot, and only when artifacts did not already decide. The allowance counts
        # pages, not snapshots. An incomplete/error response means unknown; the artifact deadline still applies.
        if [ "$jobs_read" -eq 0 ]; then
            ended=$(ended_candidates "$level") || ended=''
            jobs_read=1
        fi
        decided=$( { awk 'NF == 4 { print $1 }' <<< "$facts"
            printf '%s\n' "$ended"; } | sort -n -u | grep -c . || true)
        if [ "$decided" -ge "$candidates" ]; then break; fi
        if [ $((SECONDS - start)) -ge "$collect_limit" ]; then
            printf '::warning title=Vector draw::Draw %s: %s of %s candidates decided in %s s; assigning what qualified.\n' \
                "$level" "$decided" "$candidates" "$((SECONDS - start))"
            break
        fi
        delay=$pause
        if (( ${#early[@]} )); then
            delay=${early[0]}
            early=("${early[@]:1}")
        fi
        sleep "$delay"
    done
    # By rank: the i-th qualifying candidate gets the i-th missing item, the costliest first.
    pairs=()
    name="$prefix-$attempt-assign-$level"
    for ((i = 0; i < ${#missing[@]} && i < ${#qualified[@]}; i += 1)); do
        pairs+=("${missing[i]}x${qualified[i]}")
        name+="-${missing[i]}x${qualified[i]}"
    done
    count=$(((${#missing[@]} - ${#pairs[@]}) * next))
    for ((i = 1; i <= count; i += 1)); do
        list+="${list:+, }$i"
    done
    {
        printf 'name=%s\n' "$name"
        printf 'count=%s\n' "$count"
        printf 'candidates=[%s]\n' "$list"
    } >> "$GITHUB_OUTPUT"
    {
        printf 'level\t%s\n' "$level"
        printf 'candidates\t%s\n' "$candidates"
        printf 'decided\t%s\n' "$decided"
        printf 'qualified\t%s\n' "${qualified[*]:-none}"
        printf 'missing\t%s\n' "${missing[*]:-none}"
        printf 'probe_fastest_ns\t%s\n' "$fastest"
        awk 'NF == 4 { printf "probe_rank\tcandidate %s class %s median_ns %s %s\n", $3, $2, $4, $1 == 0 ? "normal" : $1 == 1 ? "degraded" : "unknown" }' <<< "$ranked"
        for pair in "${pairs[@]}"; do
            printf 'item %s\tcandidate %s\n' "${pair%x*}" "${pair#*x}"
        done
    } > "$RUNNER_TEMP/vector-assignment"
    summary "draw $level: $decided of $candidates candidates decided in $((SECONDS - start)) s ($polls polls); qualified: ${qualified[*]:-none}; assigned: ${pairs[*]:-none}; next draw: $count candidates"
}

take()
{
    local level=$1 candidate=$2 verdict=$3 record=$4 start=$SECONDS item='' decision held names at found configuration shard shards collector=0
    [[ "$level" =~ ^[1-9]$ && "$candidate" =~ ^[1-9][0-9]*$ ]] || die "take: bad arguments: $*"
    test -f "$record" || die "take: no record $record"
    collector_runs "$level" || collector=$?
    [ "$collector" -ne 2 ] || die "cannot establish whether draw $level's collector reran within the REST allowance/reserve; refusing an earlier assignment"
    if [ "$verdict" != qualified ] && [ "$attempt" -eq 1 ]; then
        decision='redraw: the CPU does not qualify'
    elif [ "$collector" -eq 0 ]; then
        if [ "$verdict" != qualified ]; then
            decision='redraw: the CPU does not qualify'
        else
            # The collector decides once enough candidates qualified, or all decided.
            # Most first-draw assignments appear quickly; poll progressively at first
            # (3, 3, 5, 5, 10 s for the default >=15 s cadence) then fall back to $poll.
            # Keep the regular backoff state for any failed listing.
            local -a early=()
            local delay short=$((poll / 3))
            if (( attempt == 1 && level == 1 )); then
                if (( poll >= 15 )); then
                    early=(3 3 5 5 10)
                elif (( short > 0 )); then
                    early=("$short" "$((poll - short))" "$short" "$((poll - short))")
                fi
            fi
            found=''
            while [ -z "$found" ] && [ $((SECONDS - start)) -lt "$take_limit" ]; do
                if names=$(artifact_names); then
                    next_pause 0
                else
                    early=()
                    names=''
                    next_pause 1
                fi
                if found=$(assignment "$names" "$attempt" "$level"); then
                    found=${found:-none}
                else
                    found=''
                    delay=$pause
                    if (( ${#early[@]} )); then
                        delay=${early[0]}
                        early=("${early[@]:1}")
                    fi
                    sleep "$delay"
                fi
            done
            item=$(awk -v candidate="$candidate" '$2 == candidate { print $1 }' <<< "$found")
            if [ -n "$item" ]; then
                decision="took $item"
            elif [ -n "$found" ]; then
                decision='redraw: candidates of a higher rank took the items'
            else
                printf '::warning title=Vector draw::Draw %s: no assignment in %s s; ending as a redraw.\n' "$level" "$take_limit"
                decision='redraw: no assignment came'
            fi
        fi
    else
        # A rerun of the failed jobs: the latest earlier attempt's assignment stands, whose holder reruns its item.
        names=$(artifact_names) || die "the run's artifacts couldn't be listed"
        held=''
        at=$((attempt - 1))
        while [ -z "$held" ] && [ "$at" -ge 1 ]; do
            if found=$(assignment "$names" "$at" "$level"); then
                held="$at $(awk -v candidate="$candidate" '$2 == candidate { print $1 }' <<< "$found")"
            fi
            at=$((at - 1))
        done
        item=${held#* }
        if [ -z "$held" ] || [ -z "$item" ]; then
            item=''
            decision='redraw: it held no item'
        elif [ "$verdict" = qualified ]; then
            decision="took $item again (assigned in attempt ${held%% *})"
        else
            printf 'decision\tfailed: its rerun of item %s drew a CPU that does not qualify\n' "$item" >> "$record"
            die "Candidate $candidate of draw $level holds item $item (assigned in attempt ${held%% *}), and its rerun drew a CPU that doesn't qualify ($(sed -n 's/^cpu\t//p' "$record")). No test failed: rerun the failed jobs to draw again."
        fi
    fi
    printf 'decision\t%s\n' "$decision" >> "$record"
    if [ -n "$item" ]; then
        configuration=$(item_configuration "$item")
        shard=${item:1}
        shards=$(item_shards "$item")
        [ -n "$configuration" ] && [ "$shard" -le "$shards" ] || die "item $item is none of the row's: ${items[*]}"
        {
            printf 'BUSTER_VECTOR_ITEM=%s\n' "$item"
            # A row's configuration is a sanitizer, the build's; a job's settings are its own (its draw's workflow).
            if [ "$row_arch" != job ]; then
                printf 'BUSTER_SANITIZER=%s\n' "$configuration"
            else
                printf 'BUSTER_DRAW_CONFIGURATION=%s\n' "$configuration"
            fi
            printf 'BUSTER_SHARD=%s\n' "$shard"
            printf 'BUSTER_VECTOR_SHARDS=%s\n' "$shards"
            # A vector configuration's item 1 builds its product; a native item builds its own and shares none.
            printf 'BUSTER_VECTOR_BUILDER=%s\n' "$([ "$shard" -eq 1 ] && [ "$row_arch" = vector ] && echo 1 || echo 0)"
        } >> "${GITHUB_ENV:?}"
        # The line tools/ci/costs.c reads for the row of the candidate's log.
        printf 'Vector item %s: %s, shard %s of %s\n' "$item" "$configuration" "$shard" "$shards"
    fi
    summary "draw $level, candidate $candidate: $decision"
}

# The speed class of a CPU by its model name, for the collector's rank (#2658): 1 for the model that ran the hosted
# suites and built the products fastest, 2 for the next, 3 for any other. The cost tables' scales (tools/ci/costs/,
# 29 November 2026) put an EPYC 9V45 at 0.74 of a Xeon 8573C's time and an EPYC 9V74 at 0.93; the MSan product built in
# 348-439 s on 9V45s, 488 s on a 9V74 and 510 s on a Xeon 6973P-C (candidate 46336941182, whose 6973P-C, ranked with
# the 9V45s then, built it), and TSan's longest shard ran 1,239 s on a Xeon 8370C.
vector_speed()
{
    case "$1" in
        *"EPYC 9V45"*) echo 1 ;;
        *"EPYC 9V74"* | *"Xeon(R) 6973P"*) echo 2 ;;
        *) echo 3 ;;
    esac
}

# A candidate's first step, before any checkout but its draw's own (the script and the probe): builds
# tools/ci/vector-probe.c, beside this script, with the explicit vector target's flags (cmake/BusterSettings.cmake's,
# which tools/ci/changes.c's self-test keeps in step) by the image's cc, the hosted toolchain not yet installed, and runs
# it. Any failure to run is a CPU that doesn't qualify: one without x86-64-v4 may stop at an instruction the flags let
# the probe itself use. Writes the candidate's record (RUNNER_TEMP/vector-draw/record), the step's outputs (`verdict`,
# the verdict's first word; `prefix`, this attempt's records'; `product`, a vector configuration's products') and
# BUSTER_VECTOR_PROBE, which a shared product's install runs again (tools/ci/hosted-product.sh).
probe()
{
    local level=$1 candidate=$2 draw="${RUNNER_TEMP:?}/vector-draw" source status=0 verdict=qualified missing cpu speed speed_status=skipped speed_ns=''
    [[ "$level" =~ ^[1-9]$ && "$candidate" =~ ^[1-9][0-9]*$ ]] || die "probe: bad arguments: $*"
    : "${GITHUB_OUTPUT:?}" "${GITHUB_ENV:?}"
    source="$(dirname -- "${BASH_SOURCE[0]}")/vector-probe.c"
    mkdir -p "$draw"
    cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64-v4 -maes -mgfni -mvaes -mavx512vbmi -mavx512vbmi2 -mavx512vpopcntdq -mavx512bitalg -mavx512vnni "$source" -o "$draw/probe"
    "$draw/probe" > "$draw/features" 2>&1 || status=$?
    cat "$draw/features"
    missing=$(awk -F '\t' 'NF == 2 && $2 == "no" { printf "%s%s", separator, $1; separator = " " }' "$draw/features")
    if [ "$status" -ne 0 ]; then
        verdict="unqualified (status $status)"
        missing=${missing:-unknown: the probe stopped}
    fi
    cpu=$(sed -n '/^model name[[:space:]]*:[[:space:]]*/{s///p;q}' "${VECTOR_DRAW_CPUINFO:-/proc/cpuinfo}")
    speed=$(vector_speed "$cpu")
    : > "$draw/speed"
    if [ "$status" -eq 0 ]; then
        # Product installation reruns the no-argument ISA probe. Timing is a separate, optional invocation so a
        # stopped clock or an overloaded runner cannot change that qualification or the product's identity.
        speed_status=0
        timeout --kill-after=1s 3s "$draw/probe" --speed > "$draw/speed" 2>&1 || speed_status=$?
        cat "$draw/speed"
        if [ "$speed_status" -eq 0 ]; then
            speed_ns=$(awk -F '\t' '$1 == "speed_ns" {
                count += 1;
                if (NF == 2 && $2 ~ /^[1-9][0-9]*$/ && length($2) <= 10 && $2 + 0 <= 2000000000) ns = $2;
            } END { if (count == 1 && ns != "") print ns }' "$draw/speed")
        fi
        if [ -n "$speed_ns" ]; then speed+="-t$speed_ns"; fi
    fi
    {
        printf 'level\t%s\n' "$level"
        printf 'candidate\t%s\n' "$candidate"
        printf 'runner\t%s\n' "${RUNNER_NAME:-}"
        printf 'cpu\t%s\n' "$cpu"
        printf 'cpus\t%s\n' "$(nproc)"
        printf 'probe\t%s\n' "$verdict"
        printf 'missing\t%s\n' "${missing:-none}"
        printf 'speed\t%s\n' "$speed"
        printf 'speed_status\t%s\n' "$speed_status"
        awk -F '\t' '$1 ~ /^speed_(sample_[123]_ns|rounds|checksum)$/ { print }' "$draw/speed"
        if [ -n "$speed_ns" ]; then
            printf 'speed_ns\t%s\n' "$speed_ns"
        else
            printf 'speed_ns\tunknown\n'
        fi
    } > "$draw/record"
    summary "draw $level, candidate $candidate: $cpu, $verdict, speed $speed (measurement status $speed_status)"
    {
        printf 'verdict=%s\n' "${verdict%% *}"
        printf 'speed=%s\n' "$speed"
        printf 'prefix=%s-%s\n' "$prefix" "$attempt"
        printf 'product=%s-%s\n' "$product_prefix" "$attempt"
    } >> "$GITHUB_OUTPUT"
    printf 'BUSTER_VECTOR_PROBE=%s\n' "$draw/probe" >> "$GITHUB_ENV"
}

# Wait until the download's own lookup (ListArtifacts by name, the helper's `find`) serves the artifact $1, which the
# run's listing names, for configuration $2's product. The listing named a finalized product about a second before the
# lookup served it, and download-artifact asks once (#3301). Polled every $served_poll s, at most $served_limit s;
# an artifact the lookup never serves fails here, closed, as the download would.
served()
{
    local name=$1 configuration=$2 start=$SECONDS lookups=0 found
    while true; do
        lookups=$((lookups + 1))
        if found=$("$VECTOR_ARTIFACT_NODE" "$VECTOR_ARTIFACT_HELPER" find "$name"); then
            if [ -n "$found" ]; then
                [ "$lookups" -eq 1 ] || summary "the download's lookup served $configuration's product after $((SECONDS - start)) s ($lookups lookups)"
                return 0
            fi
        fi
        [ $((SECONDS - start)) -lt "$served_limit" ] || die "the run's artifacts list $name, but the download's lookup of it found none in $served_limit s ($lookups lookups)"
        sleep "$served_poll"
    done
}

# Item 2's native checker is optional. The owner has already built its original optimized checker IR
# and other link inputs. After the head start, keep looking while Ninja builds the ordinary local object.
checker_product()
(
    local prefix="sanitizer-checker-${BUSTER_SANITIZER:?}-O$optimization-$attempt-" start=$SECONDS names found fallback=
    local tree=${1:?configured owner build tree}
    # Ninja handles SIGTERM by stopping and reaping its compiler processes and removing unfinished outputs.
    trap 'if [ -n "$fallback" ]; then kill -TERM "$fallback" 2>/dev/null || true; wait "$fallback" || true; fi' EXIT
    while true; do
        if [ -n "$fallback" ] && ! kill -0 "$fallback" 2>/dev/null; then
            wait "$fallback" || die "local checker code generation failed"
            fallback=
            summary "the owner finished its native checker locally"
            return 0
        fi
        if names=$(artifact_names); then
            found=$(grep -E "^${prefix}[0-9a-f]{64}\$" <<< "$names" || true)
            if [ -n "$found" ]; then
                [ "$(wc -l <<< "$found")" -eq 1 ] || die "multiple checker objects for this attempt"
                if [ "$("$VECTOR_ARTIFACT_NODE" "$VECTOR_ARTIFACT_HELPER" find "$found")" = "$found" ]; then
                    printf 'name=%s\ndigest=%s\n' "$found" "${found#"$prefix"}" >> "${GITHUB_OUTPUT:?}"
                    return
                fi
            fi
        fi
        if [ -z "$fallback" ] && [ $((SECONDS - start)) -ge "${VECTOR_DRAW_CHECKER_LIMIT:-30}" ]; then
            ninja -C "$tree" -f build-Release.ninja -j "$(nproc)" Release/codegen/main_unit_checker/native.o &
            fallback=$!
        fi
        sleep "$served_poll"
    done
)

product()
{
    local configuration=$1 builder start=$SECONDS polls=0 names latest holder level job jobs run_attempt=1 status=unknown conclusion=unknown name found
    local identity_holder='' jobs_read=0 selected_attempt=0 listed_attempt listed_status listed_conclusion
    [ -n "$configuration" ] && [ "$(item_configuration "${configuration:0:1}1")" = "$configuration" ] || die "product: no configuration $configuration in ${configurations[*]}"
    builder="${configuration:0:1}1"
    : "${GITHUB_OUTPUT:?}"
    while true; do
        polls=$((polls + 1))
        if names=$(artifact_names); then
            next_pause 0
        else
            next_pause 1
            [ $((SECONDS - start)) -lt "$product_limit" ] || die "no complete artifact listing for $configuration's product before the deadline"
            sleep "$((pause > product_poll ? pause : product_poll))"
            continue
        fi
        latest=$(assigning_attempt "$names")
        holder=''
        for ((level = 1; level <= levels; level += 1)); do
            if [ -z "$holder" ]; then
                holder=$( { assignment "$names" "$latest" "$level" || true; } | awk -v item="$builder" -v level="$level" '$1 == item { print level, $2 }')
            fi
        done
        if [ -n "$holder" ]; then
            job="Vector draw ${holder% *}, candidate ${holder#* } $row"
            if [ "$attempt" -gt 1 ] && [ "$identity_holder" != "$latest $holder" ]; then
                # Identity, once per holder: queued/rerun jobs must not reuse a carried-over product. Unknown,
                # incomplete or rate-limited jobs data cannot establish identity and therefore fails closed.
                jobs=$(attempt_jobs) || die "cannot establish $configuration's builder attempt within the REST allowance/reserve; refusing an earlier product"
                found=''
                while IFS=$'\t' read -r listed_attempt listed_status listed_conclusion name; do
                    if [ "$name" = "$job" ] || [[ "$name" == *" / $job" ]]; then
                        found+="$listed_attempt $listed_status $listed_conclusion"$'\n'
                    fi
                done <<< "$jobs"
                [ "$(grep -c . <<< "$found" || true)" -eq 1 ] || die "cannot identify exactly one builder of $configuration in this attempt's jobs"
                read -r run_attempt status conclusion <<< "$found"
                [[ "$run_attempt" = "$attempt" || "$run_attempt" = earlier ]] || die "invalid builder attempt $run_attempt"
                identity_holder="$latest $holder"
                # Its uploads end before it does. Always refresh artifacts after learning it completed.
                continue
            fi
            selected_attempt=$run_attempt
            if [ "$run_attempt" = earlier ]; then
                # Carried over from an earlier attempt: its product is the latest attempt's before this one.
                selected_attempt=$( { grep -oE "^$product_prefix-[0-9]+-$configuration-[0-9a-f]{64}\$" <<< "$names" || true; } | sed -E "s/^$product_prefix-([0-9]+)-.*/\\1/" |
                    awk -v now="$attempt" '$1 < now && $1 > best { best = $1 } END { print best + 0 }')
            fi
            found=$(grep -E "^$product_prefix-$selected_attempt-$configuration-[0-9a-f]{64}\$" <<< "$names" || true)
            [ "$(grep -c . <<< "$found" || true)" -le 1 ] || die "attempt $selected_attempt has $(grep -c . <<< "$found") products of $configuration: $(tr '\n' ' ' <<< "$found")"
            if [ "$selected_attempt" -gt 0 ] && [ -n "$found" ]; then
                served "$found" "$configuration"
                printf 'name=%s\ndigest=%s\n' "$found" "${found##*-}" >> "$GITHUB_OUTPUT"
                summary "the product of $configuration: $found, built by draw ${holder% *}'s candidate ${holder#* } in attempt $selected_attempt, after $((SECONDS - start)) s ($polls polls)"
                return 0
            fi
            if grep -qx "$prefix-$selected_attempt-builder-$configuration-ended" <<< "$names"; then
                status=completed
                conclusion='publication finished'
            fi
            [ "$status" != completed ] || die "The holder of item $builder (draw ${holder% *}, candidate ${holder#* }) ended ($conclusion) in attempt $selected_attempt without publishing $configuration's product, which this item installs: see its job. Rerun the failed jobs: it reruns first."
            if [ "$attempt" -eq 1 ] && [ "$jobs_read" -eq 0 ]; then
                # One optional early-failure snapshot, only if the product/ended artifacts have not decided.
                # A builder normally publishes its ended marker even after setup/build/upload failure; a lost
                # runner without a marker is covered by this snapshot and the existing product deadline.
                jobs_read=1
                if jobs=$(attempt_jobs); then
                    found=''
                    while IFS=$'\t' read -r listed_attempt listed_status listed_conclusion name; do
                        if [ "$name" = "$job" ] || [[ "$name" == *" / $job" ]]; then
                            found+="$listed_status $listed_conclusion"$'\n'
                        fi
                    done <<< "$jobs"
                    if [ "$(grep -c . <<< "$found" || true)" -eq 1 ]; then
                        read -r status conclusion <<< "$found"
                    fi
                fi
                continue
            fi
        elif [ "$latest" -gt 0 ] && assignment "$names" "$latest" "$levels" > /dev/null; then
            die "No candidate holds item $builder, which builds $configuration's product: its last draw assigned it to none. No test failed: re-run all jobs to draw again."
        fi
        [ $((SECONDS - start)) -lt "$product_limit" ] || die "no product of $configuration in $product_limit s (its builder: item $builder, ${holder:-not yet assigned})"
        sleep "$product_poll"
    done
}

# The local charged-request count, separately from the quota deltas shared with other runs. The two samples are
# ordinary metadata requests and are inside the bound, not extra rate_limit queries hidden from the accounting.
rest_report()
{
    local records=$1 ledger requests total=0 bound=$((10 + 2 * (${#items[@]} - ${#configurations[@]})))
    local before='' after='' first_reset='' last_reset='' directory name expected missing=0
    printf '\n### Repository REST requests (attempt %s)\n\n' "$attempt"
    printf '| Caller | Requests |\n| --- | ---: |\n'
    for ledger in "$records"/"$prefix-$attempt-rest-"*/*.tsv "$rest_ledger"; do
        [ -f "$ledger" ] || continue
        requests=$(awk -F '\t' 'NR == 1 { if ($0 != "request\tstatus\tremaining\treset\tendpoint") exit 1; next }
            NF != 5 || $1 !~ /^[0-9]+$/ || $1 != NR - 1 { exit 1 } END { if (NR < 1) exit 1; print NR - 1 }' "$ledger") || die "invalid REST ledger: $ledger"
        total=$((total + requests))
        directory=${ledger%/*}
        printf '| %s/%s | %s |\n' "${directory##*/}" "${ledger##*/}" "$requests"
    done
    # Every candidate that recorded its decision and every collector that published an assignment must retain its
    # ledger. Failed commands can also have ledgers without a completed draw, and are included by the loop above.
    for directory in "$records"/"$prefix-$attempt-draw-"* "$records"/"$prefix-$attempt-assign-"*; do
        [ -d "$directory" ] || continue
        name=${directory##*/}
        if [[ "$name" == "$prefix-$attempt-draw-"* ]]; then
            expected="$records/$prefix-$attempt-rest-draw-${name#"$prefix-$attempt-draw-"}/take.tsv"
        else
            name=${name#"$prefix-$attempt-assign-"}
            expected="$records/$prefix-$attempt-rest-collect-${name%%-*}/assign.tsv"
        fi
        if [ ! -f "$expected" ]; then
            printf '\nMissing request ledger: `%s`.\n' "${expected#"$records"/}"
            missing=$((missing + 1))
        fi
    done
    for directory in "$records"/"$prefix-$attempt-evidence-"*; do
        [ -f "$directory/record" ] || continue
        if [[ "$(field product "$directory/record")" == installed\ * ]]; then
            expected="$records/$prefix-$attempt-rest-draw-$(field level "$directory/record")-$(field candidate "$directory/record")/product.tsv"
            if [ ! -f "$expected" ]; then
                printf '\nMissing product request ledger: `%s`.\n' "${expected#"$records"/}"
                missing=$((missing + 1))
            fi
        fi
    done
    ledger="$records/$prefix-$attempt-rest-collect-1/assign.tsv"
    if [ -f "$ledger" ]; then
        before=$(awk -F '\t' 'NR == 2 { print $3 }' "$ledger")
        first_reset=$(awk -F '\t' 'NR == 2 { print $4 }' "$ledger")
    fi
    after=$(awk -F '\t' 'NR == 2 { print $3 }' "$rest_ledger")
    last_reset=$(awk -F '\t' 'NR == 2 { print $4 }' "$rest_ledger")
    printf '\nCounted **%s REST requests** from this attempt. ' "$total"
    if [ "$attempt" -eq 1 ]; then
        printf 'Hard first-attempt ceiling: **%s** (%s at 30 runs/hour).\n' "$bound" "$((30 * bound))"
    else
        printf 'Rerun identity reads have a separate limit of six per command (seven for collector 1 including its sample).\n'
    fi
    printf '\nShared quota remaining: %s before / %s after; reset epochs: %s / %s.\n' "${before:-unavailable}" "${after:-unavailable}" "${first_reset:-unavailable}" "${last_reset:-unavailable}"
    if [[ "$before" =~ ^[0-9]+$ && "$after" =~ ^[0-9]+$ ]] && [ "$first_reset" = "$last_reset" ]; then
        printf 'Observed shared-quota delta: %s. This includes concurrent workflows and excludes the first sample itself.\n' "$((before - after))"
    else
        printf 'No comparable header delta: a sample is unavailable or the quota window changed.\n'
    fi
    [ "$missing" -eq 0 ] || die "REST accounting is incomplete: $missing request ledgers are missing"
    [ "$attempt" -ne 1 ] || [ "$total" -le "$bound" ] || die "REST request ceiling exceeded: $total > $bound"
}

# The ledgers that rest_report requires of the records the artifact names $1 hold, this attempt's, which $1 lacks, a
# line each: a candidate's for its draw's record, a collector's for its assignment. A product's ledger travels in its
# candidate's artifact, and an item's evidence uploads before its candidate's ledger, in the same job.
unlisted_ledgers()
{
    local names=$1 name ledger level
    while IFS= read -r name; do
        case "$name" in
            "$prefix-$attempt-draw-"*) ledger="$prefix-$attempt-rest-draw-${name#"$prefix-$attempt-draw-"}" ;;
            "$prefix-$attempt-assign-"*)
                level=${name#"$prefix-$attempt-assign-"}
                ledger="$prefix-$attempt-rest-collect-${level%%-*}"
                ;;
            *) continue ;;
        esac
        grep -Fxq -- "$ledger" <<< "$names" || printf '%s\n' "$ledger"
    done <<< "$names"
}

# The verdict job's wait for the listing (`settle`): until it names every ledger unlisted_ledgers asks for, polled every
# $served_poll s (a failed listing backs off as a draw's does), at most $served_limit s. Past that, a warning, and the
# verdict fails what its download still lacks.
settle()
{
    local start=$SECONDS listings=0 names missing='' status
    while true; do
        listings=$((listings + 1))
        status=0
        names=$(artifact_names) || status=$?
        next_pause "$status"
        if [ "$status" -eq 0 ]; then
            missing=$(unlisted_ledgers "$names")
            if [ -z "$missing" ]; then
                [ "$listings" -eq 1 ] || summary "the run's listing named every request ledger the verdict requires after $((SECONDS - start)) s ($listings listings)"
                return 0
            fi
        fi
        if [ $((SECONDS - start)) -ge "$served_limit" ]; then
            if [ "$status" -ne 0 ]; then
                printf '::warning title=Vector draw::no listing of the run'\''s artifacts succeeded at the end of %s s (%s listings); the verdict reads what its download finds\n' "$served_limit" "$listings"
            else
                printf '::warning title=Vector draw::after %s s (%s listings), the run'\''s listing still lacks %s; the verdict reads what its download finds\n' "$served_limit" "$listings" "${missing//$'\n'/ }"
            fi
            return 0
        fi
        sleep "$((status == 0 ? served_poll : pause))"
    done
}

verdict()
{
    local records=$1 latest at name names level holder holders evidence passing item report product built configuration incomplete=() failed=()
    test -d "$records" || die "verdict: no directory $records"
    rest_get "repos/${GITHUB_REPOSITORY:?}/actions/runs/${GITHUB_RUN_ID:?}/attempts/$attempt" > /dev/null || true
    names=$(find "$records" -mindepth 1 -maxdepth 1 -printf '%f\n')
    latest=$(assigning_attempt "$names")
    holders=''
    if [ "$latest" -gt 0 ]; then
        for level in 1 2 3 4 5 6 7 8 9; do
            holders+=$(assignment "$names" "$latest" "$level" | sed "s/\$/ $level/" || true)
            holders+=$'\n'
        done
    fi
    report="${RUNNER_TEMP:-/tmp}/vector-verdict.md"
    {
        printf '## Vector row %s, attempt %s\n\n' "$row" "$attempt"
        printf 'Assignments from attempt %s.\n\n' "$latest"
        printf '| Attempt | Draw | Candidate | CPU | Probe | Decision |\n| ---: | ---: | ---: | --- | --- | --- |\n'
        for name in "$records"/"$prefix"-*-draw-*/record; do
            [ -e "$name" ] || continue
            at=${name#"$records"/"$prefix"-}
            at=${at%%-*}
            [ "$at" -ge "$latest" ] || continue
            printf '| %s | %s | %s | %s | %s | %s |\n' "$at" "$(field level "$name")" "$(field candidate "$name")" \
                "$(field cpu "$name")" "$(field probe "$name")" "$(field decision "$name")"
        done | sort -t '|' -k 2,2n -k 3,3n -k 4,4n
    } > "$report"
    rest_report "$records" >> "$report"
    {
        printf '\n### Item results\n\n'
        printf '| Item | Configuration | Shard | Draw | Candidate | Attempt | CPU | Product | Result |\n'
        printf '| --- | --- | ---: | ---: | ---: | ---: | --- | --- | --- |\n'
    } >> "$report"
    for item in "${items[@]}"; do
        configuration=$(item_configuration "$item")
        holder=$(awk -v item="$item" '$1 == item { print $3, $2 }' <<< "$holders")
        if [ -z "$holder" ]; then
            incomplete+=("$item")
            printf '| %s | %s | %s | | | | | | no qualifying CPU drawn |\n' "$item" "$configuration" "${item:1}" >> "$report"
            continue
        fi
        if [ "$(wc -l <<< "$holder")" -ne 1 ]; then
            failed+=("$item")
            printf '| %s | %s | %s | | | | | | assigned %s times |\n' "$item" "$configuration" "${item:1}" "$(wc -l <<< "$holder")" >> "$report"
            continue
        fi
        # The holder's passing executions in the assignments' attempt and the reruns after it: item 1 of a configuration
        # with the product it built, the others with one they installed; every native item with the compiler it built.
        # A job's item has neither product nor kernels: its steps passed, on the CPU its probe qualified.
        built=installed
        [ "${item:1}" != 1 ] && [ "$row_arch" = vector ] || built=built
        passing=0
        evidence=''
        for ((at = latest; at <= attempt; at += 1)); do
            name="$records/$prefix-$at-evidence-$item/record"
            if [ -e "$name" ] && [ "$(field level "$name") $(field candidate "$name")" = "$holder" ] &&
                [ "$(field probe "$name")" = qualified ] && [ "$(field suite "$name")" = passed ] && [ "$(field item "$name")" = "$item" ] &&
                [ "$(field configuration "$name")" = "$configuration" ] && [ "$(field shard "$name")" = "${item:1}" ] &&
                { [ "$row_arch" = job ] || { [ "$(field host-vector "$name")" = 1 ] && [ -n "$(field target "$name")" ] && [ -n "$(field cpu "$name")" ] &&
                    [ "$(field kernels "$name")" = "benchmark-lexer x86_64_encoder.c: 0 files differ, 0 files (0.00% of bytes) need the scalar lexer for a part" ] &&
                    [[ "$(field product "$name")" =~ ^$built\ [0-9a-f]{64}$ ]]; }; } &&
                [[ "$(field decision "$name")" == "took $item"* ]]; then
                passing=$((passing + 1))
                evidence=$name
            fi
        done
        if [ "$passing" -eq 1 ]; then
            product=$(field product "$evidence")
            product=${product:-none -}
            printf '| %s | %s | %s | %s | %s | %s | %s | %s %.12s | passed |\n' "$item" "$configuration" "${item:1}" "${holder% *}" "${holder#* }" \
                "$(evidence_attempt "$evidence")" "$(field cpu "$evidence")" "${product%% *}" "${product#* }" >> "$report"
        else
            failed+=("$item")
            printf '| %s | %s | %s | %s | %s | | | | %s passing executions |\n' "$item" "$configuration" "${item:1}" "${holder% *}" "${holder#* }" "$passing" >> "$report"
        fi
    done
    cat "$report"
    if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
        cat "$report" >> "$GITHUB_STEP_SUMMARY"
    fi
    if [ "${#failed[@]}" -ne 0 ]; then
        printf '::error title=Vector row::Item(s) %s have no single passing, complete execution by their holder: see its jobs.\n' "${failed[*]}"
    fi
    if [ "${#incomplete[@]}" -ne 0 ]; then
        printf '::error title=Vector row incomplete::incomplete: no qualifying CPU drawn for item(s) %s. No test failed: re-run all jobs to draw again.\n' "${incomplete[*]}"
    fi
    [ "${#failed[@]}" -eq 0 ] && [ "${#incomplete[@]}" -eq 0 ]
}

# A record's field $1 in the file $2.
field()
{
    sed -n "s/^$1\t//p" "$2" | head -n 1
}

# The attempt in an evidence record's artifact directory's name.
evidence_attempt()
{
    local at=${1%/record}
    at=${at##*/"$prefix"-}
    printf '%s\n' "${at%%-*}"
}

case "${1:-}" in
    probe)
        [ $# -eq 3 ] || { echo 'usage: vector-draw.sh probe LEVEL CANDIDATE' >&2; exit 2; }
        probe "$2" "$3"
        ;;
    assign)
        [ $# -eq 4 ] || { echo 'usage: vector-draw.sh assign LEVEL CANDIDATES NEXT' >&2; exit 2; }
        assign "$2" "$3" "$4"
        ;;
    take)
        [ $# -eq 5 ] || { echo 'usage: vector-draw.sh take LEVEL CANDIDATE VERDICT RECORD' >&2; exit 2; }
        take "$2" "$3" "$4" "$5"
        ;;
    checker-product) checker_product "$2" ;;
    product)
        [ $# -eq 2 ] || { echo 'usage: vector-draw.sh product CONFIGURATION' >&2; exit 2; }
        product "$2"
        ;;
    settle)
        [ $# -eq 1 ] || { echo 'usage: vector-draw.sh settle' >&2; exit 2; }
        settle
        ;;
    verdict)
        [ $# -eq 2 ] || { echo 'usage: vector-draw.sh verdict RECORDS' >&2; exit 2; }
        verdict "$2"
        ;;
    *)
        echo 'usage: vector-draw.sh probe LEVEL CANDIDATE | assign LEVEL CANDIDATES NEXT | take LEVEL CANDIDATE VERDICT RECORD | product CONFIGURATION | settle | verdict RECORDS' >&2
        exit 2
        ;;
esac
