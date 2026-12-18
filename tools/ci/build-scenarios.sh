#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# The reviewed #2040 scenario bundle, version 3 (#5400). Stage it on a hosted runner or before requesting the Benchpress lock.
set -euo pipefail
pin=d4d0573ac678ee0a3f56cd1867aa5d2cc0d4499c
directory=docs/measurements/build-scenarios-2040
fetch=$(dirname -- "$0")/fetch-performance.sh

case "${1:-}" in
    stage)
        [[ $# == 2 ]] || exit 2
        destination=$(realpath -m -- "$2")
        [[ ! -e $destination && ! -L $destination ]] || { echo 'use a new scenario staging directory' >&2; exit 2; }
        bash "$fetch" "$pin" "$directory" "$destination" >&2
        printf '%s\n' "$destination/$directory"
        ;;
    qualify)
        [[ $# == 1 ]] || exit 2
        work=$(mktemp -d)
        trap 'rm -rf -- "$work"' EXIT
        bash "$fetch" "$pin" "$directory" "$work/pinned"
        bash "$work/pinned/$directory/test.sh"
        ;;
    *) echo 'usage: build-scenarios.sh stage NEW_DIRECTORY | qualify' >&2; exit 2 ;;
esac
