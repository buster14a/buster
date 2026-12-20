#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# The RAD Debugger's source tree into DESTINATION at the pinned commit checked by tools/ci/fetch-pinned.c.
set -euo pipefail
destination=${1:?usage: fetch-raddebugger.sh DESTINATION}
here=$(cd -- "$(dirname -- "$0")" && pwd)
tool=$(mktemp)
trap 'rm -f -- "$tool"' EXIT
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$here/fetch-pinned.c" -o "$tool"
"$tool" raddebugger "$destination"
