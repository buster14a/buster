#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Capture under the runner lock; validate and compare the sealed record on a hosted runner.
# This never selects a prepared binary for production measurements.
set -euo pipefail
shopt -s inherit_errexit
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=''
reference_directory=''
capture_output=''
child=''
command_status=0
cases=(version baked preprocess parse check object invalid sqlite link run)
producer_fields=(configuration flags target link-inputs generated-inputs.sha256 cmake-cache sources source)
reference_fields=(configuration flags target sources source)

fail()
{
    printf 'zen5-qualify: %s\n' "$*" >&2
    exit 1
}

cleanup()
{
    if [ -n "$reference_directory" ]; then
        rm -rf -- "$reference_directory" || return 1
        reference_directory=''
    fi
    if [ -n "$work" ]; then
        rm -rf -- "$work" || return 1
        work=''
    fi
}

finish()
{
    local status=$? pid
    trap - EXIT
    trap '' INT TERM HUP
    # Also cover failure outside a normal wait. The supervisor reaps its process groups before cleanup.
    for pid in $(jobs -pr); do kill -TERM -- "-$pid" 2>/dev/null || true; done
    wait || true
    cleanup || status=1
    if [ "$status" -ne 0 ] && [ -n "$capture_output" ]; then
        printf 'format\tbuster-zen5-qualification-v1\nstatus\tpartial\n' > "$capture_output/state.tsv"
        rm -f -- "$capture_output/files.sha256"
    fi
    exit "$status"
}

stop()
{
    local pid
    trap '' INT TERM HUP
    # Bash tracks the launch/assignment interval as a job too.
    for pid in $(jobs -pr); do kill -TERM -- "-$pid" 2>/dev/null || true; done
    wait || true
    exit "$1"
}
trap finish EXIT
trap 'stop 130' INT
trap 'stop 143' TERM
trap 'stop 129' HUP

hash()
{
    sha256sum < "$1" | cut -c 1-64
}

field()
{
    awk -F '\t' -v key="$2" '$1 == key && NF == 2 { print $2; count++ } END { if (count != 1) exit 1 }' "$1"
}

shape()
{
    local base placements
    base=$(field "$1/identity.tsv" base)
    placements=$(field "$1/identity.tsv" placements)
    sides=(head)
    if [ "$base" != none ]; then sides+=(base); fi
    variants=(ordinary)
    case "$placements" in
        none) ;;
        checker) [ "$base" != none ]; variants+=(0 16 32 48) ;;
        legacy) [ "$base" != none ]; variants+=(0 1088 2112 3136) ;;
        *) fail 'invalid placement inventory' ;;
    esac
}

# Names are generated from the admitted identity, never discovered from the capture's comparison directories.
files()
{
    local side variant product name suffix
    printf '%s\n' identity.tsv state.tsv capabilities.tsv preparation.tsv verification.tsv native-costs.tsv results.tsv binaries.tsv oracle-input.c oracle-runtime.tsv
    for suffix in stdout stderr supervisor.log; do printf 'oracle-loader.%s\n' "$suffix"; done
    printf '%s\n' producer-records/sysroot-packages.tsv
    for product in reference prepared; do
        for name in version c17 c23; do
            for suffix in stdout stderr supervisor.log; do printf 'oracle-%s-%s.%s\n' "$product" "$name" "$suffix"; done
        done
    done
    for side in "${sides[@]}"; do
        for name in "${producer_fields[@]}"; do printf 'producer-records/%s-%s\n' "$side" "$name"; done
        for name in "${reference_fields[@]}"; do printf 'reference-%s-%s\n' "$side" "$name"; done
        for variant in "${variants[@]}"; do
            for suffix in stdout stderr supervisor.log; do printf 'bake-%s-%s.%s\n' "$side" "$variant" "$suffix"; done
            for product in reference prepared; do
                printf '%s/%s/%s/program.o\n' "$side" "$variant" "$product"
                for name in "${cases[@]}"; do
                    for suffix in stdout stderr supervisor.log; do printf '%s/%s/%s/%s.%s\n' "$side" "$variant" "$product" "$name" "$suffix"; done
                done
            done
        done
    done
}

expected_results()
{
    local side variant product name status
    printf 'side\tvariant\tproduct\tcase\tstatus\n'
    for side in "${sides[@]}"; do
        for variant in "${variants[@]}"; do
            for product in reference prepared; do
                for name in "${cases[@]}"; do
                    status=0
                    if [ "$name" = invalid ]; then status=1; fi
                    printf '%s\t%s\t%s\t%s\t%s\n' "$side" "$variant" "$product" "$name" "$status"
                done
            done
        done
    done
}

expected_binary_keys()
{
    local side variant product
    printf 'side\tvariant\tproduct\n'
    for side in "${sides[@]}"; do
        for variant in "${variants[@]}"; do
            for product in reference prepared; do printf '%s\t%s\t%s\n' "$side" "$variant" "$product"; done
        done
    done
}

inventory()
{
    local output=$1 sealed=$2 name parent
    test -z "$(find "$output" ! -type f ! -type d -print -quit)" || fail 'capture contains a link or special file'
    files | LC_ALL=C sort > "$work/names"
    if [ "$sealed" = yes ]; then printf '%s\n' files.sha256 >> "$work/names"; LC_ALL=C sort -o "$work/names" "$work/names"; fi
    while IFS= read -r name; do printf '%s\0' "$name"; done < "$work/names" > "$work/expected-files"
    (cd "$output" && find . -type f -printf '%P\0' | LC_ALL=C sort -z) > "$work/actual-files"
    cmp -s -- "$work/expected-files" "$work/actual-files" || fail 'missing or extra capture file'
    : > "$work/directories"
    while IFS= read -r name; do
        parent=${name%/*}
        while [ "$parent" != "$name" ]; do
            printf '%s\n' "$parent" >> "$work/directories"
            name=$parent
            parent=${name%/*}
        done
    done < "$work/names"
    LC_ALL=C sort -u -o "$work/directories" "$work/directories"
    while IFS= read -r name; do printf '%s\0' "$name"; done < "$work/directories" > "$work/expected-directories"
    (cd "$output" && find . -mindepth 1 -type d -printf '%P\0' | LC_ALL=C sort -z) > "$work/actual-directories"
    cmp -s -- "$work/expected-directories" "$work/actual-directories" || fail 'missing or extra capture directory'
}

manifest()
{
    local output=$1 name
    (cd "$output" && files | LC_ALL=C sort | while IFS= read -r name; do printf '%s\0' "$name"; done | xargs -0 -r sha256sum --)
}

oracle_runtime()
{
    local output=$1 live=$2 directory path
    directory=$(field "$output/oracle-runtime.tsv" root)
    [[ "$directory" =~ ^/[a-zA-Z0-9_./+-]+/oracle$ && "$directory" != *//* ]] || fail 'invalid oracle runtime root'
    [[ "/${directory#/}/" != */./* && "/${directory#/}/" != */../* ]] || fail 'noncanonical oracle runtime root'
    printf 'format\tbuster-zen5-oracle-runtime-v1\nroot\t%s\nstatus\t0\n' "$directory" > "$work/runtime"
    cmp -s -- "$work/runtime" "$output/oracle-runtime.tsv" || fail 'oracle loader admission failed or is incomplete'
    test -s "$output/oracle-loader.supervisor.log" && test ! -s "$output/oracle-loader.stderr" || fail 'oracle loader emitted diagnostics or lacks supervision'
    # GNU ld.so --list can print the executable's unnamed map first and the virtual vDSO has no on-disk path.
    # Every named resolution must name a flat sealed library or the invoked sealed interpreter.
    # Reject unknown output, unresolved dependencies, duplicate names and even a single fallback into host paths.
    awk -v root="$directory" '
        function address(value) { return value ~ /^\(0x[0-9a-f]+\)$/ }
        function library(name) { return name ~ /^[a-zA-Z0-9_.+-]+$/ && name != "." && name != ".." }
        NR == 1 && $0 ~ /^\t \(0x[0-9a-f]+\)$/ { next }
        NF == 2 && $1 == "linux-vdso.so.1" && address($2) { vdso++; next }
        NF == 2 && $1 == root "/bin/loader" && address($2) { loader++; print $1; next }
        NF == 4 && $2 == "=>" && address($4) {
            if ($3 == root "/bin/loader" && $1 ~ /^\/[^[:space:]]*\/ld-linux-x86-64\.so\.2$/) {
                loader++; print $3
            } else if (library($1) && $3 == root "/lib/" $1 && !seen[$1]++) {
                libraries++; print $3
            } else { bad=1 }
            next
        }
        { bad=1 }
        END { exit bad || vdso != 1 || loader != 1 || libraries < 1 }
    ' "$output/oracle-loader.stdout" > "$work/runtime-paths" || fail 'oracle dependency escaped the sealed runtime or was unresolved'
    if [ "$live" = yes ]; then
        while IFS= read -r path; do
            test -f "$path" && test ! -L "$path" && [ "$(realpath "$path")" = "$path" ] || fail 'oracle dependency is not a regular sealed path'
        done < "$work/runtime-paths"
    fi
}

probe_oracle()
{
    local directory=$1 output=$2
    supervise "$output/oracle-loader" 15 env -i "PATH=$PATH" LC_ALL=C "$directory/bin/loader" \
        --inhibit-cache --library-path "$directory/lib" --list "$directory/bin/oracle"
    printf 'format\tbuster-zen5-oracle-runtime-v1\nroot\t%s\nstatus\t%s\n' "$directory" "$command_status" > "$output/oracle-runtime.tsv"
    oracle_runtime "$output" yes
}

validate_records()
{
    local output=$1 name side variant product
    expected_results > "$work/results"
    cmp -s -- "$work/results" "$output/results.tsv" || fail 'missing, extra, duplicate or unsuccessful command result'
    expected_binary_keys > "$work/binary-keys"
    cut -f 1-3 "$output/binaries.tsv" > "$work/actual-binary-keys"
    cmp -s -- "$work/binary-keys" "$work/actual-binary-keys" || fail 'incomplete binary identity inventory'
    awk -F '\t' 'NR == 1 { if ($0 != "side\tvariant\tproduct\tinput_sha256\texecutable_sha256") exit 1; next }
        NF != 5 || length($4) != 64 || $4 !~ /^[0-9a-f]+$/ || length($5) != 64 || $5 !~ /^[0-9a-f]+$/ { exit 1 }
        $3 == "reference" && $4 != $5 { exit 1 }' "$output/binaries.tsv" || fail 'invalid binary identity'
    awk -F '\t' 'NF != 2 || $1 !~ /^[a-z0-9./-]+$/ || $2 != "yes" || seen[$1]++ { bad=1 }
        END { exit bad || NR != 71 }' "$output/capabilities.tsv" || fail 'incomplete CPU/OS admission result'
    oracle_runtime "$output" no
    for product in reference prepared; do
        for name in version c17 c23; do
            test -s "$output/oracle-$product-$name.stdout" && test -s "$output/oracle-$product-$name.supervisor.log" || fail 'empty oracle capture'
        done
    done
    for side in "${sides[@]}"; do
        for name in "${producer_fields[@]}"; do test -s "$output/producer-records/$side-$name" || fail 'empty producer metadata'; done
        for name in "${reference_fields[@]}"; do test -s "$output/reference-$side-$name" || fail 'empty reference metadata'; done
        printf '%s\n%s\n' "$(field "$output/identity.tsv" "$side")" "$(field "$output/identity.tsv" "${side}_tree")" > "$work/source"
        cmp -s -- "$work/source" "$output/reference-$side-source" || fail 'reference source differs from bundle identity'
        cmp -s -- "$work/source" "$output/producer-records/$side-source" || fail 'producer source differs from bundle identity'
        for variant in "${variants[@]}"; do
            test -s "$output/bake-$side-$variant.supervisor.log" || fail 'empty baking supervision record'
            for product in reference prepared; do
                test -s "$output/$side/$variant/$product/program.o" || fail 'empty emitted object'
                for name in "${cases[@]}"; do test -s "$output/$side/$variant/$product/$name.supervisor.log" || fail 'empty command supervision record'; done
            done
        done
    done
    awk -F '\t' 'NR == 1 { valid = NF == 2 && $1 == "residual_baking_seconds" && $2 ~ /^[0-9]+$/ }
        NR == 2 { valid = valid && NF == 2 && $1 == "native_qualification_seconds" && $2 ~ /^[0-9]+$/ }
        NR == 3 { valid = valid && NF == 2 && $1 == "reference_preparation_seconds" && ($2 == "unknown" || $2 ~ /^[0-9]+$/) }
        NR == 4 { valid = valid && $0 == "lock_occupation_seconds\tunknown" }
        END { exit !valid || NR != 4 }' "$output/native-costs.tsv" || fail 'invalid native cost record'
}

# Every target command runs under the existing subreaper. Its log stays separate from compared diagnostics.
# Returning only after wait also prevents baking, command failure or cancellation from leaving descendants alive.
supervise()
{
    local prefix=$1 seconds=$2
    shift 2
    command_status=0
    set -m
    "$work/build-budget" single bash -c '
        prefix=$1; seconds=$2; shift 2
        # A compiler can leave its address-space teardown to an exit helper.
        # Keep teardown in the process for this supervised behavioral capture.
        export BUSTER_EXIT_HELPER=0
        exec timeout --kill-after=5s "${seconds}s" "$@" > "$prefix.stdout" 2> "$prefix.stderr"
    ' bash "$prefix" "$seconds" "$@" > "$prefix.supervisor.log" 2>&1 &
    child=$!
    set +m
    wait "$child" || command_status=$?
    child=''
}

capture_command()
{
    local name=$1 expected=0
    shift
    supervise "$directory/$name" 30 "$@"
    printf '%s\t%s\t%s\t%s\t%s\n' "$side" "$variant" "$product" "$name" "$command_status" >> "$output/results.tsv"
    if [ "$name" = invalid ]; then expected=1; fi
    [ "$command_status" -eq "$expected" ] || fail "$side/$variant/$product/$name returned $command_status, expected $expected"
}

capture()
{
    local bundle=$1 output=$2 started=$SECONDS bake_started baking_seconds
    local current builds placements side variant product compiler reference source binary before name target tree placement_side
    test ! -e "$output" && test ! -L "$output" || fail 'capture destination already exists'
    mkdir -p -- "$output"
    output=$(realpath "$output")
    capture_output=$output
    printf 'format\tbuster-zen5-qualification-v1\nstatus\tpartial\n' > "$output/state.tsv"
    # Record even early failed admission attempts. There is deliberately no runtime bypass for this gate.
    work=$(mktemp -d "${RUNNER_TEMP:?}/zen5-qualification.XXXXXXXX")
    current=${BUSTER_COMPILER:?}
    builds=${BUSTER_BENCHMARK_BUILDS:?}
    bundle=$(realpath "$bundle")
    cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic "$root/tools/ci/zen5-capabilities.c" -o "$work/capabilities"
    "$work/capabilities" > "$output/capabilities.tsv"
    cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic "$root/tools/ci/measurement-bundle.c" -o "$work/measurement-bundle"
    "$work/measurement-bundle" verify "$bundle" "$bundle/identity.tsv"
    cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic "$root/tools/ci/build-budget.c" -o "$work/build-budget"
    cp -- "$bundle/identity.tsv" "$output/identity.tsv"
    cp -- "$bundle/records/preparation.tsv" "$output/preparation.tsv"
    cp -- "$bundle.verification.tsv" "$output/verification.tsv"
    shape "$output"
    mkdir "$output/producer-records"
    cp -- "$bundle/records/sysroot-packages.tsv" "$output/producer-records/sysroot-packages.tsv"
    for side in "${sides[@]}"; do
        for name in "${producer_fields[@]}"; do cp -- "$bundle/records/$side-$name" "$output/producer-records/$side-$name"; done
    done
    printf 'side\tvariant\tproduct\tcase\tstatus\n' > "$output/results.tsv"
    printf 'side\tvariant\tproduct\tinput_sha256\texecutable_sha256\n' > "$output/binaries.tsv"
    bake_started=$SECONDS
    for side in "${sides[@]}"; do
        # All full resource copies stay below RUNNER_TEMP. /build/ preserves each revision's own header lookup.
        cp -R -- "$bundle/$side" "$work/$side"
        for variant in "${variants[@]}"; do
            binary="$work/$side/build/compiler"
            if [ "$variant" != ordinary ]; then binary="$work/$side/build/placements/compiler-$variant"; fi
            hash "$binary" > "$work/input-$side-$variant.sha256"
            supervise "$output/bake-$side-$variant" 30 "$binary" bake-tables "$binary.baked"
            [ "$command_status" -eq 0 ] || fail "baking $side/$variant failed"
            chmod 0755 "$binary.baked"
            mv -- "$binary.baked" "$binary"
        done
    done
    baking_seconds=$((SECONDS-bake_started))
    cat > "$output/oracle-input.c" <<'PRAGMA'
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define BUNDLE_VALUE 7
BUNDLE_VALUE
#pragma GCC diagnostic pop
PRAGMA
    local -a oracle loader
    # A --library-path hint alone permits a fallback into the consumer's system directories. Admit the actual
    # startup resolution before invoking the oracle, with loader injection variables absent from both commands.
    loader=(env -i "PATH=$PATH" LC_ALL=C "$bundle/oracle/bin/loader" --inhibit-cache --library-path "$bundle/oracle/lib")
    probe_oracle "$bundle/oracle" "$output"
    for product in reference prepared; do
        oracle=(env -i "PATH=$PATH" LC_ALL=C "LD_LIBRARY_PATH=${LD_LIBRARY_PATH:-}" "${BUSTER_PPF_PRAGMA_ORACLE:?}")
        if [ "$product" = prepared ]; then
            oracle=("${loader[@]}" "$bundle/oracle/bin/oracle")
        fi
        for name in version c17 c23; do
            target="-std=$name"
            if [ "$name" = version ]; then target=--version; fi
            supervise "$output/oracle-$product-$name" 15 "${oracle[@]}" "$target" < "$output/oracle-input.c"
            [ "$command_status" -eq 0 ] || fail "$product oracle $name failed"
        done
    done
    for side in "${sides[@]}"; do
        source=$root
        if [ "$side" = base ]; then source="$builds/base"; fi
        git -C "$source" diff --quiet HEAD --
        git -C "$source" rev-parse HEAD 'HEAD^{tree}' > "$output/reference-$side-source"
        printf '%s\n%s\n' "$(field "$output/identity.tsv" "$side")" "$(field "$output/identity.tsv" "${side}_tree")" > "$work/source"
        cmp -s -- "$work/source" "$output/reference-$side-source" || fail 'reference revision does not match the bundle'
        target=$(cd "$source" && ./build.sh print-output --config Release)
        tree=$(dirname -- "$(dirname -- "$target")")
        cp -- "$tree/build.sh.configuration" "$output/reference-$side-configuration"
        (cd "$source" && ./build.sh print-compile-flags --config Release) | tr '\0' '\n' > "$output/reference-$side-flags"
        (cd "$source" && ./build.sh print-sources) | tr '\0' '\n' > "$output/reference-$side-sources"
        clang -march=znver5 -dM -E -x c /dev/null | LC_ALL=C sort > "$output/reference-$side-target"
        reference_directory=$(mktemp -d "$source/build/zen5-reference.XXXXXXXX")
        for variant in "${variants[@]}"; do
            reference=$current
            if [ "$side" = base ]; then reference="$source/build/compiler"; fi
            test "$reference" -ef "$source/build/compiler"
            if [ "$variant" != ordinary ]; then
                placement_side=head
                if [ "$side" = base ]; then placement_side=main; fi
                cp -- "$builds/$placement_side/compiler-$variant" "$reference_directory/compiler-$variant"
                reference="$reference_directory/compiler-$variant"
            fi
            for product in reference prepared; do
                compiler=$reference
                before=$(hash "$compiler")
                if [ "$product" = prepared ]; then
                    compiler="$work/$side/build/compiler"
                    if [ "$variant" != ordinary ]; then compiler="$work/$side/build/placements/compiler-$variant"; fi
                    before=$(cat "$work/input-$side-$variant.sha256")
                fi
                printf '%s\t%s\t%s\t%s\t%s\n' "$side" "$variant" "$product" "$before" "$(hash "$compiler")" >> "$output/binaries.tsv"
                local directory="$output/$side/$variant/$product" corpus="$bundle/corpus"
                mkdir -p "$directory"
                capture_command version "$compiler" --version
                capture_command baked "$compiler" test-baked-tables
                capture_command preprocess "$compiler" -E -P --buster-headers "$root/tests/ci/zen5-bundle/driver.c"
                capture_command parse "$compiler" parse -fsyntax-only --buster-headers "$root/tests/ci/zen5-bundle/driver.c"
                capture_command check "$compiler" -fsyntax-only --buster-headers -Wall -Werror "$root/tests/ci/zen5-bundle/driver.c"
                # Identical output paths avoid inventing a diagnostic normalization rule; retain each object afterward.
                rm -f -- "$work/program.o" "$work/program"
                capture_command object "$compiler" --lanes 1 --verify --buster-headers -march=x86-64 -c "$root/tests/ci/zen5-bundle/driver.c" -o "$work/program.o"
                cp -- "$work/program.o" "$directory/program.o"
                capture_command invalid "$compiler" -fsyntax-only "$root/tests/ci/feedback/invalid.c"
                capture_command sqlite "$compiler" -fsyntax-only --predefines "$corpus/provenance/gnu17-pinned-predefines.txt" \
                    --clang-features --target=x86_64-linux-gnu -march=znver5 -std=gnu17 -nostdinc \
                    -isystem "$corpus/headers/usr/lib/clang/23/include" -isystem "$corpus/headers/usr/local/include" \
                    -isystem "$corpus/headers/usr/include" -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_THREADSAFE=0 \
                    -DSQLITE_ENABLE_MEMSYS5 -DSQLITE_ENABLE_RTREE "-I$corpus/sqlite" "$corpus/sqlite/sqlite3.c"
                capture_command link clang -no-pie "$work/program.o" -o "$work/program"
                capture_command run "$work/program"
            done
        done
        rm -rf -- "$reference_directory"
        reference_directory=''
    done
    printf 'residual_baking_seconds\t%s\nnative_qualification_seconds\t%s\nreference_preparation_seconds\t%s\nlock_occupation_seconds\tunknown\n' \
        "$baking_seconds" "$((SECONDS-started))" "${BUSTER_REFERENCE_PREPARATION_SECONDS:-unknown}" > "$output/native-costs.tsv"
    inventory "$output" no
    validate_records "$output"
    # Every supervised wait completed. Clean derived executables and source copies before publishing success.
    cleanup
    printf 'format\tbuster-zen5-qualification-v1\nstatus\tcomplete\n' > "$output/state.tsv"
    manifest "$output" > "$output/files.sha256"
    printf 'capture_digest=%s\n' "$(hash "$output/files.sha256")" >> "${GITHUB_OUTPUT:?}"
}

report()
{
    local output=$1 status=0 side variant name suffix review digest=${BUSTER_QUALIFICATION_DIGEST:-}
    [[ "$digest" =~ ^[0-9a-f]{64}$ ]] || fail 'independent successful capture digest is required'
    output=$(realpath "$output")
    test -f "$output/files.sha256" && test ! -L "$output/files.sha256" || fail 'capture seal is missing'
    [ "$(hash "$output/files.sha256")" = "$digest" ] || fail 'capture seal differs from successful job output'
    work=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/zen5-report.XXXXXXXX")
    cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic "$root/tools/ci/measurement-bundle.c" -o "$work/measurement-bundle"
    "$work/measurement-bundle" verify-identity "$output/identity.tsv"
    shape "$output"
    inventory "$output" yes
    manifest "$output" > "$work/manifest"
    cmp -s -- "$work/manifest" "$output/files.sha256" || fail 'capture contents do not match the independent seal'
    printf 'format\tbuster-zen5-qualification-v1\nstatus\tcomplete\n' > "$work/state"
    cmp -s -- "$work/state" "$output/state.tsv" || fail 'incomplete qualification capture'
    validate_records "$output"
    review="$output.report"
    test ! -L "$review" || fail 'review destination is a link'
    mkdir -p -- "$review"
    for name in version c17 c23; do
        for suffix in stdout stderr; do
            if ! cmp -s -- "$output/oracle-reference-$name.$suffix" "$output/oracle-prepared-$name.$suffix"; then
                printf 'difference\toracle-%s.%s\n' "$name" "$suffix"
                status=1
            fi
        done
    done
    for side in "${sides[@]}"; do
        for variant in "${variants[@]}"; do
            for name in "${cases[@]}"; do
                for suffix in stdout stderr; do
                    if ! cmp -s -- "$output/$side/$variant/reference/$name.$suffix" "$output/$side/$variant/prepared/$name.$suffix"; then
                        printf 'difference\t%s/%s/%s.%s\n' "$side" "$variant" "$name" "$suffix"
                        status=1
                    fi
                done
            done
            if ! cmp -s -- "$output/$side/$variant/reference/program.o" "$output/$side/$variant/prepared/program.o"; then
                printf 'difference\t%s/%s/program.o\n' "$side" "$variant"
                status=1
            fi
        done
        # Recipe/probe changes remain explicit review evidence; none of them authorizes a production switch.
        diff -u "$output/reference-$side-flags" "$output/producer-records/$side-flags" > "$review/$side-flags.diff" || [ "$?" -eq 1 ]
        diff -u "$output/reference-$side-target" "$output/producer-records/$side-target" > "$review/$side-target.diff" || [ "$?" -eq 1 ]
    done
    printf 'capture_verified\t1\nbehavior_equivalent\t%s\nproduction_switch\tnot-authorized-by-this-report\n' "$((status == 0))"
    cat "$output/preparation.tsv" "$output/verification.tsv" "$output/native-costs.tsv"
    return "$status"
}

case "${1:-}" in
    capture) [ "$#" -eq 3 ]; capture "$2" "$3" ;;
    report) [ "$#" -eq 2 ]; report "$2" ;;
    oracle)
        [ "$#" -eq 3 ]
        work=$(mktemp -d "${RUNNER_TEMP:?}/zen5-oracle.XXXXXXXX")
        cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic "$root/tools/ci/build-budget.c" -o "$work/build-budget"
        probe_oracle "$(realpath "$2")" "$3"
        ;;
    *) echo 'usage: zen5-qualify.sh capture BUNDLE OUTPUT | report OUTPUT | oracle DIRECTORY OUTPUT' >&2; exit 2 ;;
esac
