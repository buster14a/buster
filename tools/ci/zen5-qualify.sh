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
cases=(baked link invalid run)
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
        printf 'format\tbuster-zen5-qualification-v2\nstatus\tpartial\n' > "$capture_output/state.tsv"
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
    local base
    base=$(field "$1/identity.tsv" base)
    sides=(head)
    if [ "$base" != none ]; then sides+=(base); fi
}

# Names are generated from the admitted identity, never discovered from the capture's comparison directories.
files()
{
    local side product name suffix
    printf '%s\n' identity.tsv state.tsv capabilities.tsv preparation.tsv verification.tsv native-costs.tsv results.tsv binaries.tsv
    printf '%s\n' producer-records/sysroot-packages.tsv
    for side in "${sides[@]}"; do
        for name in "${producer_fields[@]}"; do printf 'producer-records/%s-%s\n' "$side" "$name"; done
        for name in "${reference_fields[@]}"; do printf 'reference-%s-%s\n' "$side" "$name"; done
        for suffix in stdout stderr supervisor.log; do printf 'bake-%s.%s\n' "$side" "$suffix"; done
        for product in reference prepared; do
            printf '%s/%s/program\n' "$side" "$product"
            for name in "${cases[@]}"; do
                for suffix in stdout stderr supervisor.log; do printf '%s/%s/%s.%s\n' "$side" "$product" "$name" "$suffix"; done
            done
        done
    done
}

expected_results()
{
    local side product name status
    printf 'side\tproduct\tcase\tstatus\n'
    for side in "${sides[@]}"; do
        for product in reference prepared; do
            for name in "${cases[@]}"; do
                status=0
                if [ "$name" = invalid ]; then status=1; fi
                printf '%s\t%s\t%s\t%s\n' "$side" "$product" "$name" "$status"
            done
        done
    done
}

expected_binary_keys()
{
    local side product
    printf 'side\tproduct\n'
    for side in "${sides[@]}"; do
        for product in reference prepared; do printf '%s\t%s\n' "$side" "$product"; done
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

validate_records()
{
    local output=$1 name side product
    expected_results > "$work/results"
    cmp -s -- "$work/results" "$output/results.tsv" || fail 'missing, extra, duplicate or unsuccessful command result'
    expected_binary_keys > "$work/binary-keys"
    cut -f 1-2 "$output/binaries.tsv" > "$work/actual-binary-keys"
    cmp -s -- "$work/binary-keys" "$work/actual-binary-keys" || fail 'incomplete binary identity inventory'
    awk -F '\t' 'NR == 1 { if ($0 != "side\tproduct\tinput_sha256\texecutable_sha256") exit 1; next }
        NF != 4 || length($3) != 64 || $3 !~ /^[0-9a-f]+$/ || length($4) != 64 || $4 !~ /^[0-9a-f]+$/ { exit 1 }
        $2 == "reference" && $3 != $4 { exit 1 }' "$output/binaries.tsv" || fail 'invalid binary identity'
    awk -F '\t' 'NF != 2 || $1 !~ /^[a-z0-9./-]+$/ || $2 != "yes" || seen[$1]++ { bad=1 }
        END { exit bad || NR != 71 }' "$output/capabilities.tsv" || fail 'incomplete CPU/OS admission result'
    for side in "${sides[@]}"; do
        for name in "${producer_fields[@]}"; do test -s "$output/producer-records/$side-$name" || fail 'empty producer metadata'; done
        for name in "${reference_fields[@]}"; do test -s "$output/reference-$side-$name" || fail 'empty reference metadata'; done
        printf '%s\n%s\n' "$(field "$output/identity.tsv" "$side")" "$(field "$output/identity.tsv" "${side}_tree")" > "$work/source"
        cmp -s -- "$work/source" "$output/reference-$side-source" || fail 'reference source differs from bundle identity'
        cmp -s -- "$work/source" "$output/producer-records/$side-source" || fail 'producer source differs from bundle identity'
        test -s "$output/bake-$side.supervisor.log" || fail 'empty baking supervision record'
        for product in reference prepared; do
            test -s "$output/$side/$product/program" || fail 'empty linked executable'
            for name in "${cases[@]}"; do test -s "$output/$side/$product/$name.supervisor.log" || fail 'empty command supervision record'; done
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
    printf '%s\t%s\t%s\t%s\n' "$side" "$product" "$name" "$command_status" >> "$output/results.tsv"
    if [ "$name" = invalid ]; then expected=1; fi
    [ "$command_status" -eq "$expected" ] || fail "$side/$product/$name returned $command_status, expected $expected"
}

capture()
{
    local bundle=$1 output=$2 started=$SECONDS bake_started baking_seconds
    local current builds side product compiler reference source binary before name target tree
    test ! -e "$output" && test ! -L "$output" || fail 'capture destination already exists'
    mkdir -p -- "$output"
    output=$(realpath "$output")
    capture_output=$output
    printf 'format\tbuster-zen5-qualification-v2\nstatus\tpartial\n' > "$output/state.tsv"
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
    # The linker's inputs, which clang assembles once: every product links the same two objects.
    clang -c "$root/tests/ci/zen5-bundle/program.s" -o "$work/program.o"
    clang -c "$root/tests/ci/zen5-bundle/invalid.s" -o "$work/invalid.o"
    printf 'side\tproduct\tcase\tstatus\n' > "$output/results.tsv"
    printf 'side\tproduct\tinput_sha256\texecutable_sha256\n' > "$output/binaries.tsv"
    bake_started=$SECONDS
    for side in "${sides[@]}"; do
        # All full resource copies stay below RUNNER_TEMP.
        cp -R -- "$bundle/$side" "$work/$side"
        binary="$work/$side/build/compiler"
        hash "$binary" > "$work/input-$side.sha256"
        supervise "$output/bake-$side" 30 "$binary" bake-tables "$binary.baked"
        [ "$command_status" -eq 0 ] || fail "baking $side failed"
        chmod 0755 "$binary.baked"
        mv -- "$binary.baked" "$binary"
    done
    baking_seconds=$((SECONDS-bake_started))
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
        reference=$current
        if [ "$side" = base ]; then reference="$source/build/compiler"; fi
        test "$reference" -ef "$source/build/compiler"
        for product in reference prepared; do
            compiler=$reference
            before=$(hash "$compiler")
            if [ "$product" = prepared ]; then
                compiler="$work/$side/build/compiler"
                before=$(cat "$work/input-$side.sha256")
            fi
            printf '%s\t%s\t%s\t%s\n' "$side" "$product" "$before" "$(hash "$compiler")" >> "$output/binaries.tsv"
            local directory="$output/$side/$product"
            mkdir -p "$directory"
            capture_command baked "$compiler" test-baked-tables
            # Identical paths avoid inventing a diagnostic normalization rule; retain each executable afterward.
            rm -f -- "$work/program" "$work/invalid"
            capture_command link "$compiler" link-foreign -static -e _start -o "$work/program" "$work/program.o"
            cp -- "$work/program" "$directory/program"
            capture_command invalid "$compiler" link-foreign -static -e _start -o "$work/invalid" "$work/invalid.o"
            capture_command run "$work/program"
        done
    done
    printf 'residual_baking_seconds\t%s\nnative_qualification_seconds\t%s\nreference_preparation_seconds\t%s\nlock_occupation_seconds\tunknown\n' \
        "$baking_seconds" "$((SECONDS-started))" "${BUSTER_REFERENCE_PREPARATION_SECONDS:-unknown}" > "$output/native-costs.tsv"
    inventory "$output" no
    validate_records "$output"
    # Every supervised wait completed. Clean derived executables and source copies before publishing success.
    cleanup
    printf 'format\tbuster-zen5-qualification-v2\nstatus\tcomplete\n' > "$output/state.tsv"
    manifest "$output" > "$output/files.sha256"
    printf 'capture_digest=%s\n' "$(hash "$output/files.sha256")" >> "${GITHUB_OUTPUT:?}"
}

report()
{
    local output=$1 status=0 side name suffix review digest=${BUSTER_QUALIFICATION_DIGEST:-}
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
    printf 'format\tbuster-zen5-qualification-v2\nstatus\tcomplete\n' > "$work/state"
    cmp -s -- "$work/state" "$output/state.tsv" || fail 'incomplete qualification capture'
    validate_records "$output"
    review="$output.report"
    test ! -L "$review" || fail 'review destination is a link'
    mkdir -p -- "$review"
    for side in "${sides[@]}"; do
        for name in "${cases[@]}"; do
            for suffix in stdout stderr; do
                if ! cmp -s -- "$output/$side/reference/$name.$suffix" "$output/$side/prepared/$name.$suffix"; then
                    printf 'difference\t%s/%s.%s\n' "$side" "$name" "$suffix"
                    status=1
                fi
            done
        done
        if ! cmp -s -- "$output/$side/reference/program" "$output/$side/prepared/program"; then
            printf 'difference\t%s/program\n' "$side"
            status=1
        fi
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
    *) echo 'usage: zen5-qualify.sh capture BUNDLE OUTPUT | report OUTPUT' >&2; exit 2 ;;
esac
