#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Ninja's link input for the hosted sanitizer owner. Publish only the verified bytes, including on an incremental build.
set -euo pipefail
ir=${1:?optimized checker IR}
package=${2:?same-attempt object directory}
output=${3:?native output}
mkdir -p -- "$(dirname "$output")"
partial=$(mktemp -- "$output.XXXXXXXX")
trap 'rm -f -- "$partial"' EXIT
cp -- "$package/native.o" "$partial"
source_hash=$(sha256sum < "$ir")
native_hash=$(sha256sum < "$partial")
if ! printf '%s  checker.bc\n%s  native.o\n' "${source_hash%% *}" "${native_hash%% *}" | cmp -s - "$package/hashes"; then
    echo 'verified-checker: the local optimized IR or the native object differs from the verified manifest' >&2
    exit 1
fi
mv -fT -- "$partial" "$output"
