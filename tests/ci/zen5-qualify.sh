#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Synthetic records and generic shell stand-ins only: no Zen 5 executable runs in these fixtures.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
scratch=$(mktemp -d)
child=''
finish()
{
    local status=$?
    trap - EXIT
    if [ -n "$child" ]; then kill -TERM "$child" 2>/dev/null || true; wait "$child" || true; fi
    rm -rf -- "$scratch"
    exit "$status"
}
trap finish EXIT
script="$root/tools/ci/zen5-qualify.sh"
printf -v sha '%040d' 1
printf -v tree '%040d' 2
printf -v base '%040d' 3
printf -v base_tree '%040d' 4
printf -v digest '%064d' 5
checks=0

seal()
{
    (cd "$1" && find . -type f ! -name files.sha256 -printf '%P\0' | LC_ALL=C sort -z | xargs -0 sha256sum) > "$1/files.sha256"
    sha256sum < "$1/files.sha256" | cut -c 1-64
}

fixture()
{
    local output=$1 placements=$2 side variant product name suffix base_value=none tree_value=none revision revision_tree status
    local -a sides=(head) variants=(ordinary)
    if [ "$placements" != none ]; then sides+=(base); base_value=$base; tree_value=$base_tree; fi
    case "$placements" in checker) variants+=(0 16 32 48) ;; legacy) variants+=(0 1088 2112 3136) ;; esac
    mkdir -p "$output/producer-records"
    cat > "$output/identity.tsv" <<IDENTITY
format	buster-zen5-bundle-v1
repository	1421805693
run	123
attempt	1
head	$sha
head_tree	$tree
base	$base_value
base_tree	$tree_value
placements	$placements
target	znver5
config	Release
bake	deferred
toolchain	$digest
sysroot	$digest
harness	$sha
recipe	$digest
corpus	$digest
IDENTITY
    printf 'format\tbuster-zen5-qualification-v1\nstatus\tcomplete\n' > "$output/state.tsv"
    for ((name=0; name<71; name++)); do printf 'fixture-feature-%s\tyes\n' "$name"; done > "$output/capabilities.tsv"
    printf 'hosted_preparation_seconds\t12\nhosted_build_seconds\t10\n' > "$output/preparation.tsv"
    printf 'verification_seconds\t2\narchive_sha256\t%s\n' "$digest" > "$output/verification.tsv"
    printf 'residual_baking_seconds\t1\nnative_qualification_seconds\t3\nreference_preparation_seconds\t17\nlock_occupation_seconds\tunknown\n' > "$output/native-costs.tsv"
    printf 'side\tvariant\tproduct\tcase\tstatus\n' > "$output/results.tsv"
    printf 'side\tvariant\tproduct\tinput_sha256\texecutable_sha256\n' > "$output/binaries.tsv"
    printf 'fixture pragma input\n' > "$output/oracle-input.c"
    printf 'format\tbuster-zen5-oracle-runtime-v1\nroot\t/fixture/bundle/oracle\nstatus\t0\n' > "$output/oracle-runtime.tsv"
    printf '\tlinux-vdso.so.1 (0x1234)\n\tlibc.so.6 => /fixture/bundle/oracle/lib/libc.so.6 (0x5678)\n\t/lib64/ld-linux-x86-64.so.2 => /fixture/bundle/oracle/bin/loader (0x9012)\n' > "$output/oracle-loader.stdout"
    : > "$output/oracle-loader.stderr"
    printf 'fixture supervisor barrier\n' > "$output/oracle-loader.supervisor.log"
    printf 'fixture sysroot packages\n' > "$output/producer-records/sysroot-packages.tsv"
    for product in reference prepared; do
        for name in version c17 c23; do
            printf 'fixture oracle %s\n' "$name" > "$output/oracle-$product-$name.stdout"
            : > "$output/oracle-$product-$name.stderr"
            printf 'fixture supervisor barrier\n' > "$output/oracle-$product-$name.supervisor.log"
        done
    done
    for side in "${sides[@]}"; do
        revision=$sha; revision_tree=$tree
        if [ "$side" = base ]; then revision=$base; revision_tree=$base_tree; fi
        for name in configuration flags target link-inputs generated-inputs.sha256 cmake-cache sources source; do
            printf 'fixture %s\n' "$name" > "$output/producer-records/$side-$name"
        done
        for name in configuration flags target sources source; do printf 'fixture %s\n' "$name" > "$output/reference-$side-$name"; done
        printf '%s\n%s\n' "$revision" "$revision_tree" > "$output/producer-records/$side-source"
        cp "$output/producer-records/$side-source" "$output/reference-$side-source"
        for variant in "${variants[@]}"; do
            : > "$output/bake-$side-$variant.stdout"
            : > "$output/bake-$side-$variant.stderr"
            printf 'fixture supervisor barrier\n' > "$output/bake-$side-$variant.supervisor.log"
            for product in reference prepared; do
                mkdir -p "$output/$side/$variant/$product"
                printf '%s\t%s\t%s\t%s\t%s\n' "$side" "$variant" "$product" "$digest" "$digest" >> "$output/binaries.tsv"
                printf 'fixture object bytes\n' > "$output/$side/$variant/$product/program.o"
                for name in version baked preprocess parse check object invalid sqlite link run; do
                    status=0
                    if [ "$name" = invalid ]; then status=1; fi
                    printf '%s\t%s\t%s\t%s\t%s\n' "$side" "$variant" "$product" "$name" "$status" >> "$output/results.tsv"
                    : > "$output/$side/$variant/$product/$name.stdout"
                    : > "$output/$side/$variant/$product/$name.stderr"
                    printf 'fixture supervisor barrier\n' > "$output/$side/$variant/$product/$name.supervisor.log"
                done
            done
        done
    done
    seal "$output" > "$scratch/current-digest"
}

accept()
{
    local output=$1 supplied=${2-$(cat "$scratch/current-digest")}
    BUSTER_QUALIFICATION_DIGEST=$supplied bash "$script" report "$output" > "$scratch/report" 2> "$scratch/error" || {
        cat "$scratch/error" >&2; echo 'zen5-qualify fixture unexpectedly rejected' >&2; exit 1;
    }
    grep -Fxq $'capture_verified\t1' "$scratch/report"
    grep -Fxq $'behavior_equivalent\t1' "$scratch/report"
    grep -Fxq $'lock_occupation_seconds\tunknown' "$scratch/report"
    checks=$((checks+1))
}

reject()
{
    local output=$1 supplied=${2-$(cat "$scratch/current-digest")}
    if BUSTER_QUALIFICATION_DIGEST=$supplied bash "$script" report "$output" > "$scratch/report" 2> "$scratch/error"; then
        echo "zen5-qualify fixture unexpectedly accepted: $output" >&2; exit 1
    fi
    checks=$((checks+1))
}

mutate()
{
    rm -rf -- "$scratch/mutation" "$scratch/mutation.report"
    cp -R -- "$scratch/paired" "$scratch/mutation"
}

fixture "$scratch/ordinary" none
accept "$scratch/ordinary"
initial=$(sha256sum < "$scratch/ordinary/files.sha256")
accept "$scratch/ordinary"
test "$(sha256sum < "$scratch/ordinary/files.sha256")" = "$initial"
test -f "$scratch/ordinary.report/head-target.diff"
test ! -e "$scratch/ordinary/head-target.diff"
fixture "$scratch/legacy" legacy
accept "$scratch/legacy"
fixture "$scratch/paired" checker
accept "$scratch/paired"
paired_digest=$(cat "$scratch/current-digest")

# Re-seal structural mutations deliberately: each rejection must come from the closed schema, not a stale hash.
mutate
rm -rf -- "$scratch/mutation/base"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
rm -rf -- "$scratch/mutation/head" "$scratch/mutation/base"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
rm -rf -- "$scratch/mutation/head/16"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
rm -- "$scratch/mutation/base/48/prepared/check.stderr"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
mkdir "$scratch/mutation/unexpected-empty-directory"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
printf 'extra\n' > "$scratch/mutation/unexpected"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's/status\tcomplete/status\tpartial/' "$scratch/mutation/state.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i '/base\t48\tprepared\trun/d' "$scratch/mutation/results.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -n '2p' "$scratch/mutation/results.tsv" >> "$scratch/mutation/results.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's/invalid\t1/invalid\t0/' "$scratch/mutation/results.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's/check\t0/check\t139/' "$scratch/mutation/results.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i '2d' "$scratch/mutation/binaries.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i '2s/yes/no/' "$scratch/mutation/capabilities.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
: > "$scratch/mutation/head/ordinary/prepared/program.o"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
: > "$scratch/mutation/bake-base-48.supervisor.log"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
printf 'wrong source\n' > "$scratch/mutation/reference-base-source"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's/lock_occupation_seconds\tunknown/lock_occupation_seconds\t3/' "$scratch/mutation/native-costs.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
rm "$scratch/mutation/head/0/prepared/run.stdout"
ln -s ../../reference/run.stdout "$scratch/mutation/head/0/prepared/run.stdout"
reject "$scratch/mutation" "$paired_digest"
mutate
printf 'changed bytes\n' > "$scratch/mutation/head/ordinary/prepared/preprocess.stdout"
reject "$scratch/mutation" "$paired_digest"
# An attacker rewriting both a file and the in-artifact manifest still lacks the independently supplied digest.
seal "$scratch/mutation" > /dev/null
reject "$scratch/mutation" "$paired_digest"
reject "$scratch/paired" ''
# A correctly sealed but behaviorally different command/oracle/object is also a failed qualification.
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
grep -Fxq $'capture_verified\t1' "$scratch/report"
grep -Fxq $'behavior_equivalent\t0' "$scratch/report"
mutate
printf 'different oracle\n' > "$scratch/mutation/oracle-prepared-c23.stderr"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
printf 'different object\n' > "$scratch/mutation/base/32/prepared/program.o"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"

# A sealed loader trace still has to resolve every library inside the sealed runtime, including its interpreter.
mutate
sed -i '1s/^/\t (0x00007f2d034a9000)\n/' "$scratch/mutation/oracle-loader.stdout"
accept "$scratch/mutation" "$(seal "$scratch/mutation")"
printf '\t (0x00007f2d034a9000)\n' >> "$scratch/mutation/oracle-loader.stdout"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's|/fixture/bundle/oracle/lib/libc.so.6|/lib/x86_64-linux-gnu/libc.so.6|' "$scratch/mutation/oracle-loader.stdout"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's|/fixture/bundle/oracle/lib/libc.so.6|/fixture/bundle/oracle/lib/../libc.so.6|' "$scratch/mutation/oracle-loader.stdout"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's|/fixture/bundle/oracle/bin/loader|/lib64/ld-linux-x86-64.so.2|' "$scratch/mutation/oracle-loader.stdout"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
printf '\tmissing.so => not found\n' >> "$scratch/mutation/oracle-loader.stdout"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's/status\t0/status\t1/' "$scratch/mutation/oracle-runtime.tsv"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
printf 'loader warning\n' > "$scratch/mutation/oracle-loader.stderr"
reject "$scratch/mutation" "$(seal "$scratch/mutation")"
mutate
sed -i 's|/lib64/ld-linux-x86-64.so.2 => ||' "$scratch/mutation/oracle-loader.stdout"
accept "$scratch/mutation" "$(seal "$scratch/mutation")"

# Capture failures must exist as partial attempts even if admission cannot start.
mkdir "$scratch/bin" "$scratch/runner"
cat > "$scratch/bin/cc" <<'CC'
#!/usr/bin/env bash
exit 97
CC
chmod +x "$scratch/bin/cc"
status=0
PATH="$scratch/bin:$PATH" RUNNER_TEMP="$scratch/runner" BUSTER_COMPILER=unused BUSTER_BENCHMARK_BUILDS=unused \
    bash "$script" capture "$scratch/ordinary" "$scratch/early-failure" > "$scratch/early.log" 2>&1 || status=$?
test "$status" -eq 97
grep -Fxq $'status\tpartial' "$scratch/early-failure/state.tsv"
test ! -e "$scratch/early-failure/files.sha256"
test -z "$(find "$scratch/runner" -mindepth 1 -print -quit)"
checks=$((checks+1))

# Exercise the real supervisor and shell traps with generic stand-ins. Only these private test fixtures replace
# admission/manifest compilation; the deployed script exposes no option or environment switch to bypass them.
real_cc=$(command -v cc)
# This workspace need not mount physical topology. Substitute only those read-only files at compile time;
# affinity, process groups, signal handling, adopted-child discovery and waits still use the real supervisor.
cat > "$scratch/budget-fixture.c" <<'BUDGET'
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
static FILE* fixture_fopen(const char* path, const char* mode);
#define fopen fixture_fopen
#include BUSTER_FIXTURE_BUDGET_SOURCE
#undef fopen
static FILE* fixture_fopen(const char* path, const char* mode)
{
    int cpu = 0;
    char name[64];
    FILE* file = NULL;
    if (sscanf(path, "/sys/devices/system/cpu/cpu%d/topology/%63s", &cpu, name) == 2)
    {
        file = tmpfile();
        if (file != NULL)
        {
            fprintf(file, "%d\n", strcmp(name, "core_id") == 0 ? cpu : 0);
            rewind(file);
        }
    }
    else
    {
        file = fopen(path, mode);
    }
    return file;
}
BUDGET
cat > "$scratch/bin/cc" <<'CC'
#!/usr/bin/env bash
set -euo pipefail
output='' source=''
while [ "$#" -gt 0 ]; do
    case "$1" in -o) output=$2; shift ;; *.c) source=$1 ;; esac
    shift
done
case "${source##*/}" in
    zen5-capabilities.c)
        printf '#!/usr/bin/env bash\nfor ((i=0;i<71;i++)); do printf "fixture-feature-%%s\\tyes\\n" "$i"; done\n' > "$output"
        chmod +x "$output"
        ;;
    measurement-bundle.c) printf '#!/usr/bin/env bash\nexit 0\n' > "$output"; chmod +x "$output" ;;
    build-budget.c)
        "$BUSTER_FIXTURE_CC" -std=c17 -O2 -Wall -Wextra -Werror \
            "-DBUSTER_FIXTURE_BUDGET_SOURCE=\"$source\"" "$BUSTER_FIXTURE_BUDGET" -o "$output"
        ;;
    *) exit 98 ;;
esac
CC
chmod +x "$scratch/bin/cc"
mkdir -p "$scratch/bundle/head/build" "$scratch/bundle/records"
cp "$scratch/ordinary/identity.tsv" "$scratch/bundle/identity.tsv"
cp "$scratch/ordinary/preparation.tsv" "$scratch/bundle/records/preparation.tsv"
cp "$scratch/ordinary/verification.tsv" "$scratch/bundle.verification.tsv"
cp "$scratch/ordinary/producer-records/"* "$scratch/bundle/records/"
cat > "$scratch/bundle/head/build/compiler" <<'COMPILER'
#!/usr/bin/env bash
test "${BUSTER_EXIT_HELPER:-}" = 0 || exit 99
trap '' TERM INT HUP
printf '%s\n' "$$" > "$BUSTER_FIXTURE_PID"
bash -c 'trap "" TERM INT HUP; printf "%s\n" "$$" > "$BUSTER_FIXTURE_CHILD_PID"; exec sleep 45' &
wait
COMPILER
chmod +x "$scratch/bundle/head/build/compiler"
: > "$scratch/github-output"
PATH="$scratch/bin:$PATH" RUNNER_TEMP="$scratch/runner" BUSTER_COMPILER=unused BUSTER_BENCHMARK_BUILDS=unused \
    BUSTER_EXIT_HELPER=1 BUSTER_FIXTURE_CC="$real_cc" BUSTER_FIXTURE_PID="$scratch/target.pid" BUSTER_FIXTURE_CHILD_PID="$scratch/descendant.pid" \
    BUSTER_FIXTURE_BUDGET="$scratch/budget-fixture.c" GITHUB_OUTPUT="$scratch/github-output" \
    bash "$script" capture "$scratch/bundle" "$scratch/cancelled" > "$scratch/cancelled.log" 2>&1 &
child=$!
for ((attempt=0; attempt<100; attempt++)); do
    if [ -s "$scratch/descendant.pid" ]; then break; fi
    kill -0 "$child" 2>/dev/null || {
        cat "$scratch/cancelled.log" "$scratch/cancelled/"bake-* >&2
        exit 1
    }
    sleep 0.05
done
test -s "$scratch/target.pid" && test -s "$scratch/descendant.pid"
kill -TERM "$child"
status=0
wait "$child" || status=$?
child=''
test "$status" -eq 143
! kill -0 "$(cat "$scratch/target.pid")" 2>/dev/null
! kill -0 "$(cat "$scratch/descendant.pid")" 2>/dev/null
grep -Fxq $'status\tpartial' "$scratch/cancelled/state.tsv"
test ! -e "$scratch/cancelled/files.sha256"
test ! -s "$scratch/github-output"
test -z "$(find "$scratch/runner" -mindepth 1 -print -quit)"
checks=$((checks+1))
printf 'zen5-qualify: %s checks passed (synthetic records and generic cancellation stand-ins)\n' "$checks"
