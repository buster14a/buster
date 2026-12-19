#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# The wavefront gates' corpora (tools/wavefront/wf_gates.c, #5466) into DESTINATION, the layout `wf_gates --inputs`
# reads: corpus/ (fetch-corpus.sh: SQLite 3.53, musl 1.2.5 and its generated headers, verified file by file),
# c-testsuite/ (fetch-c-testsuite.sh's pinned commit), lua/ (Lua 5.4.8's release archive, by its SHA-256) and
# raddebugger/ (fetch-raddebugger.sh's pinned commit). Each comes through its own pin: BUSTER_CI_CACHE and
# BUSTER_CI_OFFLINE mean what they mean to those scripts and to cached-download.c, so a hosted job reads the prepared
# bundle alone (tools/ci/hosted-offline.c's wavefront bundle) and never reaches the network.
set -euo pipefail
destination=${1:?usage: fetch-wavefront.sh DESTINATION}
test "$#" -eq 1
here=$(cd -- "$(dirname -- "$0")" && pwd)
mkdir -p -- "$destination"
for name in corpus c-testsuite lua raddebugger; do
    [ ! -e "$destination/$name" ] || { printf 'fetch-wavefront.sh: %s already exists\n' "$destination/$name" >&2; exit 1; }
done
if [ -n "${BUSTER_WAVEFRONT_CORPUS_SOURCE:-}" ]; then
    # The 9700X already has the pinned corpus; link it rather than extracting another copy into the campaign directory.
    test -d "$BUSTER_WAVEFRONT_CORPUS_SOURCE" || { printf 'fetch-wavefront.sh: corpus source is not a directory: %s\n' "$BUSTER_WAVEFRONT_CORPUS_SOURCE" >&2; exit 1; }
    ln -s -- "$BUSTER_WAVEFRONT_CORPUS_SOURCE" "$destination/corpus"
else
    bash "$here/fetch-corpus.sh" "$destination/corpus"
fi
bash "$here/fetch-c-testsuite.sh" "$destination/c-testsuite"
bash "$here/fetch-raddebugger.sh" "$destination/raddebugger"
# Lua 5.4.8, the version wf_gates' lua, tile and san gates were checked against (#4961). The archive is verified before
# it is extracted, offline too.
archive=$(mktemp)
download=$(mktemp)
trap 'rm -f -- "$archive" "$download"' EXIT
clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing "$here/cached-download.c" -o "$download"
"$download" https://www.lua.org/ftp/lua-5.4.8.tar.gz \
    4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae "$archive"
mkdir -p -- "$destination/lua"
tar --extract --gzip --file "$archive" --directory "$destination/lua" --strip-components=1 --no-same-owner
test -f "$destination/lua/src/lua.c"
test "$(find "$destination/c-testsuite/tests/single-exec" -name '*.c' | wc -l)" -eq 220
