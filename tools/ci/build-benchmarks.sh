#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Git/toolchain glue for the budgeted build barrier. Measurements stay in 9700x.yml; see docs/ci-builds.md.
set -euo pipefail
control=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
root=$control
if [ "${1:-}" = --source-root ]; then
    [ "$#" -ge 2 ]
    root=$(cd -- "$2" && pwd)
    shift 2
fi
script="$control/tools/ci/build-benchmarks.sh"

cleanup()
{
    local directory=$1
    [[ "$directory" == "${RUNNER_TEMP:?}/benchmark-builds."* && -f "$directory/owner" ]]
    [[ "$(cat "$directory/owner")" == "$root" ]]
    if [ -f "$directory/base/.git" ]; then
        git -C "$root" worktree remove --force "$directory/base"
    fi
    rm -rf -- "$directory"
}

case "${1:-prepare}" in
    config-id)
        [ "$#" -eq 2 ]
        # Hash both complete trees: the CMake modules and link-order data,
        # and the code-generation tools those modules build and execute.
        git -C "$root" ls-tree -rz "$2" -- build.sh CMakeLists.txt CMakePresets.json cmake tools/codegen \
            tools/ci/{session-toolchain,setup-build-tools,hosted-release,install-hosted-tools}.sh tools/ci/hosted-tools.lock |
            sha256sum | cut -d' ' -f1
        exit 0
        ;;
    cleanup)
        [ "$#" -eq 2 ]
        # A failed preparation may already have removed its directory.
        if [ -e "$2" ]; then cleanup "$2"; fi
        exit 0
        ;;
    compiler)
        [ "$#" -eq 2 ]
        cd -- "$2"
        ./build.sh --config Release --jobs "${BUSTER_BUILD_JOBS:?}"
        exit 0
        ;;
    prepare) [ "$#" -le 1 ] ;;
    *) echo "usage: build-benchmarks.sh [--source-root DIR] [prepare|cleanup DIRECTORY|config-id COMMIT]" >&2; exit 2 ;;
esac

cd -- "$root"
preparation_started=$SECONDS
: "${RUNNER_TEMP:?}" "${GITHUB_ENV:?}" "${GITHUB_OUTPUT:?}"
# A comparison base (AB_BASE_SHA): a pull request's, or a requested run's paired base (/bench, the measurement bundle).
base=false
if [ -n "${AB_BASE_SHA:-}" ]; then
    [[ "${GITHUB_EVENT_NAME:?}" == pull_request || ( "$GITHUB_EVENT_NAME" == workflow_dispatch &&
        -n "${PAIRED_BASE:-}" && "$PAIRED_BASE" == "$AB_BASE_SHA" ) ]]
    [[ "$AB_BASE_SHA" =~ ^[0-9a-f]{40}$ ]]
    base=true
fi
directory=$(mktemp -d "$RUNNER_TEMP/benchmark-builds.XXXXXX")
[[ "$directory" != *$'\n'* && "$directory" != *$'\r'* ]]
printf '%s\n' "$root" > "$directory/owner"
# Publish the cleanup handle before doing anything that can fail.
printf 'directory=%s\n' "$directory" >> "$GITHUB_OUTPUT"
finish()
{
    local status=$?
    trap - EXIT
    if [ "$status" -ne 0 ]; then cleanup "$directory" || true; fi
    exit "$status"
}
trap finish EXIT
interrupted()
{
    local status=$1 pid
    trap '' INT TERM HUP
    # Includes the launch/assignment interval: Bash already tracks the background supervisor as a job.
    for pid in $(jobs -pr); do kill -TERM "$pid" 2>/dev/null || true; done
    wait || true
    exit "$status"
}
trap 'interrupted 130' INT
trap 'interrupted 143' TERM
trap 'interrupted 129' HUP
# Bash waits for the supervisor as a tracked job; the supervisor forwards cancellation and reaps its build groups.
# Do not remove their worktree from a signal trap before the supervisor has finished.
cc -std=c17 -O2 -Wall -Wextra -Werror "$control/tools/ci/build-budget.c" -o "$directory/build-budget"
if [ "$base" = true ]; then
    if ! git cat-file -e "${AB_BASE_SHA}^{commit}" 2>/dev/null; then
        GIT_TERMINAL_PROMPT=0 timeout 60s git -c credential.helper= -c http.extraHeader= fetch \
            --no-tags --no-recurse-submodules --depth=1 https://github.com/buster14a/buster.git "$AB_BASE_SHA"
    fi
    git worktree add --detach "$directory/base" "$AB_BASE_SHA"
    [ "$(git -C "$directory/base" rev-parse HEAD)" = "$AB_BASE_SHA" ]
fi
commands=(build bash "$script" compiler "$root")
if [ "$base" = true ]; then
    commands+=(::: build bash "$script" compiler "$directory/base")
fi
"$directory/build-budget" "${commands[@]}" &
wait "$!"
# Nothing is published until every compiler process has been reaped successfully.
compiler=$(./build.sh print-output --config Release)
test -x "$compiler"
test build/compiler -ef "$compiler"
if [ "$base" = true ]; then test -x "$directory/base/build/compiler"; fi
{
    printf 'BUSTER_COMPILER=%s\n' "$compiler"
    printf 'BUSTER_BENCHMARK_BUILDS=%s\n' "$directory"
} >> "$GITHUB_ENV"
printf 'preparation_seconds=%s\n' "$((SECONDS-preparation_started))" >> "$GITHUB_OUTPUT"
