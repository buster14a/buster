#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# No network or target execution: exercise the closed bundle contract and its public
# pack/install handoff with tiny executable stand-ins and deliberately bad artifacts.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
export LC_ALL=C
checks=0
fail() { printf 'measurement-bundle fixture: %s\n' "$*" >&2; exit 1; }
pass() { checks=$((checks + 1)); }
reject()
{
    local name=$1
    shift
    if "$@" > "$work/log" 2>&1; then cat "$work/log"; fail "$name was accepted"; fi
    grep -Eq 'measurement-bundle:|zen5-bundle:' "$work/log" || { cat "$work/log"; fail "$name failed without its diagnostic"; }
    pass
}
accept()
{
    local name=$1
    shift
    "$@" > "$work/log" 2>&1 || { cat "$work/log"; fail "$name was refused"; }
    pass
}

case "$#" in
    0)
        cc -std=c17 -O2 -Wall -Wextra -Werror "$root/tools/ci/measurement-bundle.c" -o "$work/reader"
        reader="$work/reader"
        ;;
    1) reader=$(realpath "$1"); test -x "$reader" ;;
    *) fail 'usage: measurement-bundle.sh [PREBUILT_READER]' ;;
esac
head=$(printf '%040d' 1)
base=$(printf '%040d' 2)
harness=$(printf '%040d' 3)
digest=$(printf '%064d' 4)
corpus_digest=$(printf 'resource corpus/MANIFESTS.sha256\n' | sha256sum | cut -c 1-64)
bundle="$work/stage/bundle"
cmake_resource='toolchain/build-tools/cmake-4.4.3-ninja-1.13.2/share/cmake-4.4/Help/generator/Visual Studio 12 2013.rst'

identity()
{
    local comparison=$1 placements=$2 tree=none toolchain_digest sysroot_digest
    if [ "$comparison" != none ]; then tree=$comparison; fi
    toolchain_digest=$("$reader" tree-digest "$bundle/toolchain")
    sysroot_digest=$("$reader" tree-digest "$bundle/sysroot")
    {
        printf 'format\tbuster-zen5-bundle-v1\nrepository\t1421805693\nrun\t42\nattempt\t1\n'
        printf 'head\t%s\nhead_tree\t%s\nbase\t%s\nbase_tree\t%s\nplacements\t%s\n' "$head" "$head" "$comparison" "$tree" "$placements"
        printf 'target\tznver5\nconfig\tRelease\nbake\tdeferred\n'
        printf 'toolchain\t%s\nsysroot\t%s\nharness\t%s\nrecipe\t%s\ncorpus\t%s\n' "$toolchain_digest" "$sysroot_digest" "$harness" "$digest" "$corpus_digest"
    } > "$work/expected.tsv"
}

fixture()
{
    local comparison=${1:-none} placements=${2:-none} path side shift
    rm -rf -- "$work/stage"
    mkdir -p "$bundle"
    for path in head/src/buster/include/stddef.h head/src/buster/include/stdint.h head/src/buster/include/stdarg.h \
        head/build/predefines.h records/head-configuration records/head-flags records/head-target records/head-link-inputs \
        corpus/MANIFESTS.sha256 corpus/sqlite/sqlite3.c corpus/provenance/gnu17-pinned-predefines.txt corpus/headers/usr/include/stdlib.h \
        toolchain/hosted-tools.lock "$cmake_resource" sysroot/usr/include/stdio.h inputs/c-testsuite/tests/single-exec/00001.c inputs/sqlite/src/main.c; do
        mkdir -p -- "$bundle/$(dirname -- "$path")"
        printf 'resource %s\n' "$path" > "$bundle/$path"
    done
    mkdir -p "$bundle/harness/tier1" "$bundle/oracle/bin"
    printf '%s\n' "$harness" > "$bundle/harness/REVISION"
    printf '%s\n' "$harness" > "$bundle/harness/tier1/REVISION"
    printf '%s\n' "$head" > "$bundle/inputs/c-testsuite.REVISION"
    printf '%s\n' "$head" > "$bundle/inputs/sqlite.REVISION"
    if [ "$comparison" != none ]; then
        for path in base/src/buster/include/stddef.h base/src/buster/include/stdint.h base/src/buster/include/stdarg.h base/build/predefines.h records/base-configuration records/base-flags \
            records/base-target records/base-link-inputs; do
            mkdir -p -- "$bundle/$(dirname -- "$path")"
            printf 'resource %s\n' "$path" > "$bundle/$path"
        done
    fi
    for path in head/build/compiler oracle/bin/oracle oracle/bin/loader; do
        printf '#!/bin/sh\necho executed >> "${FIXTURE_EXECUTION:?}"\nexit 97\n' > "$bundle/$path"
        chmod 0755 "$bundle/$path"
    done
    if [ "$comparison" != none ]; then cp -p "$bundle/head/build/compiler" "$bundle/base/build/compiler"; fi
    if [ "$placements" != none ]; then
        shifts=(0 16 32 48)
        if [ "$placements" = legacy ]; then shifts=(0 1088 2112 3136); fi
        for side in head base; do
            mkdir -p "$bundle/$side/build/placements"
            for shift in "${shifts[@]}"; do cp -p "$bundle/head/build/compiler" "$bundle/$side/build/placements/compiler-$shift"; done
        done
    fi
    find "$bundle" -type d -exec chmod 0755 {} +
    find "$bundle" -type f ! -perm /111 -exec chmod 0644 {} +
    identity "$comparison" "$placements"
}

fresh()
{
    rm -rf -- "$work/stage"
    mkdir -p "$work/stage"
    cp -a -- "$work/plain" "$bundle"
}

fixture
accept 'standalone identity' "$reader" verify-identity "$work/expected.tsv"
accept 'complete tree seal' "$reader" seal "$bundle" "$work/expected.tsv"
accept 'complete tree verification' "$reader" verify "$bundle" "$work/expected.tsv"
reject 'overwriting an immutable seal' "$reader" seal "$bundle" "$work/expected.tsv"
test "$(awk -F '\t' '$4 == "head/build/compiler" { print $3 }' "$bundle/files.tsv")" = "$(sha256sum < "$bundle/head/build/compiler" | cut -c 1-64)" || fail 'manifest SHA-256 disagrees with sha256sum'
pass
cp -a "$bundle" "$work/plain"
cp "$work/expected.tsv" "$work/plain.tsv"

# The content identity used for the pinned toolchain and sysroot, with streaming
# hashes over block boundaries and every regular file (including files.tsv).
mkdir "$work/closure"
printf resource > "$work/closure/files.tsv"
dd if=/dev/zero of="$work/closure/large" bs=65536 count=3 status=none
printf tail >> "$work/closure/large"
chmod 0644 "$work/closure/files.tsv" "$work/closure/large"
closure=$("$reader" tree-digest "$work/closure")
{
    printf 'buster-zen5-files-v1\n'
    for path in files.tsv large; do
        printf '0644\t%s\t%s\t%s\n' "$(stat -c %s "$work/closure/$path")" "$(sha256sum < "$work/closure/$path" | cut -c 1-64)" "$path"
    done
} > "$work/closure.expected"
test "$(sha256sum < "$work/closure.expected" | cut -c 1-64)" = "$closure" || fail 'streaming hashes disagree with independent sha256sum'
pass
cp -a "$work/closure" "$work/closure-copy"
test "$("$reader" tree-digest "$work/closure-copy")" = "$closure" || fail 'closure depends on its root path'
printf changed >> "$work/closure-copy/files.tsv"
test "$("$reader" tree-digest "$work/closure-copy")" != "$closure" || fail 'closure excluded files.tsv'
rm -rf "$work/closure-copy"
cp -a "$work/closure" "$work/closure-copy"
chmod 0755 "$work/closure-copy/large"
test "$("$reader" tree-digest "$work/closure-copy")" != "$closure" || fail 'closure excluded executable modes'
printf changed >> "$work/closure-copy/large"
test "$("$reader" tree-digest "$work/closure-copy")" != "$closure" || fail 'closure excluded content'
ln -s /etc/passwd "$work/closure-copy/link"
reject 'symlink in arbitrary closure' "$reader" tree-digest "$work/closure-copy"
pass

for spec in 'run 43' 'attempt 2' "head $base" "head_tree $base" "harness $base" \
    "toolchain $(printf '%064d' 5)" "sysroot $(printf '%064d' 5)" "recipe $(printf '%064d' 5)" "corpus $(printf '%064d' 5)"; do
    read -r key value <<< "$spec"
    awk -F '\t' -v OFS='\t' -v key="$key" -v value="$value" '{ if ($1 == key) $2 = value; print }' "$work/plain.tsv" > "$work/expected.tsv"
    reject "changed expected $key" "$reader" verify "$bundle" "$work/expected.tsv"
done
for spec in 'format other' 'repository 1' 'target native' 'config Debug' 'bake baked' 'placements checker' 'run 0' 'attempt 01' 'base invalid' 'head INVALID'; do
    read -r key value <<< "$spec"
    awk -F '\t' -v OFS='\t' -v key="$key" -v value="$value" '{ if ($1 == key) $2 = value; print }' "$work/plain.tsv" > "$work/expected.tsv"
    reject "invalid identity $key=$value" "$reader" verify-identity "$work/expected.tsv"
done
cp "$work/plain.tsv" "$work/expected.tsv"
printf 'head\t%s\n' "$head" >> "$work/expected.tsv"
reject 'duplicate identity key' "$reader" verify-identity "$work/expected.tsv"
sed '/^recipe\t/d' "$work/plain.tsv" > "$work/expected.tsv"
reject 'missing identity key' "$reader" verify-identity "$work/expected.tsv"
sed 's/$/\r/' "$work/plain.tsv" > "$work/expected.tsv"
reject 'CRLF identity' "$reader" verify-identity "$work/expected.tsv"
cp "$work/plain.tsv" "$work/expected.tsv"
printf '\0' >> "$work/expected.tsv"
reject 'embedded NUL identity' "$reader" verify-identity "$work/expected.tsv"
cp "$work/plain.tsv" "$work/expected.tsv"

fresh
printf changed >> "$bundle/head/build/compiler"
reject 'changed executable bytes' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
printf extra > "$bundle/extra"
reject 'unlisted file' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
rm "$bundle/head/src/buster/include/stddef.h"
reject 'missing source resource' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
chmod 0644 "$bundle/head/build/compiler"
reject 'nonexecutable compiler' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
chmod 0600 "$bundle/records/head-flags"
reject 'changed resource permissions' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
ln -s /etc/passwd "$bundle/link"
reject 'symlink in tree' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
rm "$bundle/head/src/buster/include/stddef.h"
ln -s /etc/passwd "$bundle/head/src/buster/include/stddef.h"
reject 'symlink in required resource' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
mkfifo "$bundle/pipe"
reject 'special tree entry' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
rm "$bundle/files.tsv" "$bundle/identity.tsv"
printf extra > "$bundle/"$'tab\tname'
reject 'control byte in tree name' "$reader" seal "$bundle" "$work/expected.tsv"
fresh
cp "$bundle/files.tsv" "$work/files.tsv"
rm "$bundle/files.tsv"
ln -s "$work/files.tsv" "$bundle/files.tsv"
reject 'symlink manifest' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
printf 'broken\n' > "$bundle/files.tsv"
reject 'malformed manifest' "$reader" verify "$bundle" "$work/expected.tsv"
fresh
mkdir -p "$bundle/base/build"
cp -p "$bundle/head/build/compiler" "$bundle/base/build/compiler"
rm "$bundle/files.tsv" "$bundle/identity.tsv"
reject 'unrequested base even when resealed' "$reader" seal "$bundle" "$work/expected.tsv"
test ! -e "$bundle/files.tsv" && test ! -e "$bundle/identity.tsv" || fail 'failed seal left a publication'
pass

for resource in head/build/compiler head/src/buster/include/stddef.h head/src/buster/include/stdint.h head/src/buster/include/stdarg.h head/build/predefines.h records/head-configuration \
    records/head-flags records/head-target records/head-link-inputs oracle/bin/oracle oracle/bin/loader corpus/MANIFESTS.sha256 \
    corpus/sqlite/sqlite3.c corpus/provenance/gnu17-pinned-predefines.txt corpus/headers/usr/include/stdlib.h \
    toolchain/hosted-tools.lock sysroot/usr/include/stdio.h harness/REVISION harness/tier1/REVISION inputs/c-testsuite.REVISION \
    inputs/c-testsuite/tests/single-exec/00001.c inputs/sqlite.REVISION inputs/sqlite/src/main.c; do
    fixture
    rm -- "$bundle/$resource"
    reject "resealed missing $resource" "$reader" seal "$bundle" "$work/expected.tsv"
    test ! -e "$bundle/identity.tsv" && test ! -e "$bundle/files.tsv" || fail 'failed seal left identity or manifest'
done
fixture
printf '%s\n' "$base" > "$bundle/harness/REVISION"
reject 'harness revision differs from identity' "$reader" seal "$bundle" "$work/expected.tsv"
fixture
printf changed >> "$bundle/corpus/MANIFESTS.sha256"
reject 'corpus digest differs from identity on reseal' "$reader" seal "$bundle" "$work/expected.tsv"
fixture
printf not-a-pin > "$bundle/inputs/c-testsuite.REVISION"
reject 'malformed input revision' "$reader" seal "$bundle" "$work/expected.tsv"
fixture
printf changed >> "$bundle/toolchain/hosted-tools.lock"
reject 'changed toolchain closure on reseal' "$reader" seal "$bundle" "$work/expected.tsv"
fixture
printf changed >> "$bundle/sysroot/usr/include/stdio.h"
reject 'changed sysroot closure on reseal' "$reader" seal "$bundle" "$work/expected.tsv"
for placements in none checker legacy; do
    fixture "$base" "$placements"
    accept "base with $placements placements" "$reader" seal "$bundle" "$work/expected.tsv"
    accept "verify $placements placements" "$reader" verify "$bundle" "$work/expected.tsv"
    if [ "$placements" != none ]; then
        rm "$bundle/base/build/placements/compiler-0" "$bundle/files.tsv" "$bundle/identity.tsv"
        reject "missing $placements placement on reseal" "$reader" seal "$bundle" "$work/expected.tsv"
    fi
done
fixture "$base" none
rm "$bundle/base/build/predefines.h"
reject 'missing base predefines on reseal' "$reader" seal "$bundle" "$work/expected.tsv"
fixture "$base" checker
cp -p "$bundle/head/build/compiler" "$bundle/head/build/placements/compiler-99"
reject 'extra placement' "$reader" seal "$bundle" "$work/expected.tsv"

# Archive grammar is checked independently of extraction and the externally trusted
# digest. These are validly written tar files that a producer bug could publish.
fresh
tar --format=ustar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 --blocking-factor=1 -C "$work/stage" -cf "$work/plain.tar" bundle
accept 'regular-file ustar archive' "$reader" archive "$work/plain.tar"
stream_archive()
{
    cat -- "$1" | "$reader" archive - "$2"
}
tar_bytes=$(stat -c %s -- "$work/plain.tar")
accept 'regular-file ustar archive through a pipe' stream_archive "$work/plain.tar" "$tar_bytes"
reject 'short stream' stream_archive "$work/plain.tar" "$((tar_bytes + 512))"
cp -- "$work/plain.tar" "$work/long.tar"
printf extra >> "$work/long.tar"
reject 'data beyond declared archive size' stream_archive "$work/long.tar" "$tar_bytes"
mkfifo "$work/archive-fifo"
reject 'FIFO instead of an archive' timeout 5s "$reader" archive "$work/archive-fifo"
ln -s "$work/plain.tar" "$work/archive-link"
reject 'symlink instead of an archive' "$reader" archive "$work/archive-link"
tar --format=gnu -C "$work/stage" -cf "$work/gnu.tar" bundle
reject 'GNU archive extensions' "$reader" archive "$work/gnu.tar"
tar --format=ustar -C "$work/stage" -cf "$work/duplicate.tar" bundle bundle/head/build/compiler
reject 'duplicate archive member' "$reader" archive "$work/duplicate.tar"
printf outside > "$work/stage/outside"
tar --format=ustar -C "$work/stage" -cf "$work/outside.tar" bundle outside
reject 'outside archive root' "$reader" archive "$work/outside.tar"
tar --format=ustar --transform='s|^bundle/head|bundle/../head|' -C "$work/stage" -cf "$work/traversal.tar" bundle
reject 'archive parent traversal' "$reader" archive "$work/traversal.tar"
reject 'archive parent traversal through a pipe' stream_archive "$work/traversal.tar" "$(stat -c %s -- "$work/traversal.tar")"
tar --format=ustar --transform='s|^bundle|/bundle|' -C "$work/stage" -cf "$work/absolute.tar" bundle
reject 'absolute archive path' "$reader" archive "$work/absolute.tar"
ln -s head/build/compiler "$bundle/link"
tar --format=ustar -C "$work/stage" -cf "$work/symlink.tar" bundle
reject 'archive symlink' "$reader" archive "$work/symlink.tar"
rm "$bundle/link"
ln "$bundle/head/build/compiler" "$bundle/hardlink"
tar --format=ustar -C "$work/stage" -cf "$work/hardlink.tar" bundle
reject 'archive hardlink' "$reader" archive "$work/hardlink.tar"
rm "$bundle/hardlink"
mkfifo "$bundle/pipe"
tar --format=ustar -C "$work/stage" -cf "$work/fifo.tar" bundle
reject 'archive FIFO' "$reader" archive "$work/fifo.tar"
rm "$bundle/pipe"
chmod 4755 "$bundle/head/build/compiler"
tar --format=ustar -C "$work/stage" -cf "$work/special-mode.tar" bundle
reject 'archive special permission bits' "$reader" archive "$work/special-mode.tar"
chmod 0755 "$bundle/head/build/compiler"
cp "$work/plain.tar" "$work/checksum.tar"
printf X | dd of="$work/checksum.tar" bs=1 seek=148 conv=notrunc status=none
reject 'archive checksum mismatch' "$reader" archive "$work/checksum.tar"
cp "$work/plain.tar" "$work/trailing.tar"
printf X | dd of="$work/trailing.tar" bs=1 seek="$(($(stat -c %s "$work/trailing.tar") - 1))" conv=notrunc status=none
reject 'nonzero trailing archive data' "$reader" archive "$work/trailing.tar"
head -c "$(($(stat -c %s "$work/plain.tar") - 512))" "$work/plain.tar" > "$work/short.tar"
reject 'missing second archive end block' "$reader" archive "$work/short.tar"
head -c 1025 "$work/plain.tar" > "$work/unaligned.tar"
reject 'truncated archive block' "$reader" archive "$work/unaligned.tar"
mkdir -p "$work/tiny/bundle"
printf a > "$work/tiny/bundle/file"
tar --format=ustar --blocking-factor=1 -C "$work/tiny" -cf "$work/padding.tar" bundle
printf X | dd of="$work/padding.tar" bs=1 seek=1025 conv=notrunc status=none
reject 'nonzero file padding' "$reader" archive "$work/padding.tar"
reject 'nonzero file padding through a pipe' stream_archive "$work/padding.tar" "$(stat -c %s -- "$work/padding.tar")"

# Public shell contract: immutable publication, independent run identity, closed
# extraction and no execution of an incoming compiler/oracle on a hosted CPU.
command -v zstd > /dev/null || fail 'zstd is required for public pack/install fixtures'
export RUNNER_TEMP="$work/temp" GITHUB_OUTPUT="$work/output" FIXTURE_EXECUTION="$work/executed"
export GITHUB_REPOSITORY_ID=1421805693 GITHUB_RUN_ID=42 GITHUB_SHA="$head" BUSTER_BUNDLE_ATTEMPT=1 BUSTER_BUNDLE_BASE=none
mkdir -p "$RUNNER_TEMP"
fixture
ln "$bundle/head/build/compiler" "$bundle/head/build/compiler-copy"
: > "$GITHUB_OUTPUT"
accept 'public pack' bash "$root/tools/ci/zen5-bundle.sh" pack "$bundle" "$work/expected.tsv" "$work/product"
archive_digest=$(sed -n 's/^digest=//p' "$GITHUB_OUTPUT")
identity_digest=$(sed -n 's/^identity_digest=//p' "$GITHUB_OUTPUT")
test "$archive_digest" = "$(sha256sum < "$work/product/bundle.tar.zst" | cut -c 1-64)" || fail 'wrong published archive digest'
test "$identity_digest" = "$(sha256sum < "$work/product/identity.tsv" | cut -c 1-64)" || fail 'wrong published identity digest'
grep -qx 'producer_attempt=1' "$GITHUB_OUTPUT" || fail 'producer attempt not published'
test ! -e "$FIXTURE_EXECUTION" || fail 'pack executed a target'
pass
accept 'public install' bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/installed"
test ! -e "$FIXTURE_EXECUTION" || fail 'install executed a target'
test -s "$work/installed.verification.tsv" || fail 'verification cost not recorded'
accept 'installed tree verifies' "$reader" verify "$work/installed" "$work/expected.tsv"
accept 'spaced CMake resource survives installation' cmp -- "$bundle/$cmake_resource" "$work/installed/$cmake_resource"
reject 'existing install destination' bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/installed"
reject 'wrong outer digest' bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$digest" "$identity_digest" "$work/refused"
reject 'wrong identity digest' bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$digest" "$work/refused"
reject 'another run' env GITHUB_RUN_ID=43 bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/refused"
reject 'another attempt' env BUSTER_BUNDLE_ATTEMPT=2 bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/refused"
reject 'another head' env GITHUB_SHA="$base" bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/refused"
reject 'another base' env BUSTER_BUNDLE_BASE="$base" bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/refused"
reject 'another placement selection' env BUSTER_BUNDLE_CHECKER=true bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/refused"
mkdir "$work/no-space-bin"
cat > "$work/no-space-bin/df" <<'DF'
#!/bin/sh
printf 'Avail\n0\n'
DF
chmod +x "$work/no-space-bin/df"
reject 'install needs available space before expanding the archive' env PATH="$work/no-space-bin:$PATH" \
    bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/refused"
grep -q 'staging needs .* bytes including runner headroom' "$work/log" || fail 'installer did not report the space requirement'
accept 'requested source can differ from workflow source' env GITHUB_SHA="$base" BUSTER_BUNDLE_HEAD="$head" \
    BUSTER_BUNDLE_CHECKER=false bash "$root/tools/ci/zen5-bundle.sh" install "$work/product" "$archive_digest" "$identity_digest" "$work/requested"
test ! -e "$work/refused" || fail 'failed consumer installed a tree'
pass

mkdir "$work/runtime"
printf 'verified and baked compiler\n' > "$work/runtime/compiler"
sha256sum "$work/runtime/compiler" > "$work/runtime/runtime.sha256"
runtime_digest=$(sha256sum < "$work/runtime/runtime.sha256" | cut -c 1-64)
accept 'sealed installed runtime' bash "$root/tools/ci/zen5-bundle.sh" verify-runtime "$work/runtime" "$runtime_digest"
printf 'changed compiler\n' > "$work/runtime/compiler"
reject 'changed installed executable' bash "$root/tools/ci/zen5-bundle.sh" verify-runtime "$work/runtime" "$runtime_digest"
sha256sum "$work/runtime/compiler" > "$work/runtime/runtime.sha256"
reject 'replacement runtime manifest' bash "$root/tools/ci/zen5-bundle.sh" verify-runtime "$work/runtime" "$runtime_digest"

# Benchpress starts with a shallow head. A comparison commit fetched by SHA
# may exist only at FETCH_HEAD, so its runtime worktree must use that object
# store directly. Stop at capability admission before any fixture can execute.
(
    work="$work/shallow-regression"
    bundle="$work/stage/bundle"
    mkdir "$work"
    fixture "$base" checker
    git init --quiet "$work/upstream"
    cp -a -- "$bundle/base/src" "$work/upstream/"
    git -C "$work/upstream" add src
    git -C "$work/upstream" -c user.name=Fixture -c user.email=fixture@example.invalid commit --quiet -m base
    base=$(git -C "$work/upstream" rev-parse HEAD)
    printf 'head resource\n' >> "$work/upstream/src/buster/include/stddef.h"
    git -C "$work/upstream" -c user.name=Fixture -c user.email=fixture@example.invalid commit --quiet -am head
    head=$(git -C "$work/upstream" rev-parse HEAD)
    git clone --quiet --depth=1 "file://$work/upstream" "$work/shallow"
    ! git -C "$work/shallow" cat-file -e "$base^{commit}" 2>/dev/null || fail 'comparison present before the fixture fetch'
    identity "$base" checker
    sed -i "s/^head_tree.*/head_tree\t$(git -C "$work/upstream" rev-parse "$head^{tree}")/;s/^base_tree.*/base_tree\t$(git -C "$work/upstream" rev-parse "$base^{tree}")/" "$work/expected.tsv"
    mkdir -p "$bundle/inputs/raddebugger/src/raddbg" "$bundle/harness/program-quality/docs/measurements/generated-programs-2039-2026-12-02"
    touch "$bundle/inputs/raddebugger/src/raddbg/raddbg_main.c" "$bundle/harness/program-quality/docs/measurements/generated-programs-2039-2026-12-02/capture.c"
    printf '%s\n' "$head" > "$bundle/inputs/raddebugger.REVISION"
    printf 'hosted_preparation_seconds\t1\n' > "$bundle/records/preparation.tsv"
    for side in head base; do printf 'passed\n' > "$bundle/records/$side-ownership"; done
    export GITHUB_SHA=$head BUSTER_BUNDLE_BASE=$base GITHUB_OUTPUT="$work/shallow-output"
    bash "$root/tools/ci/zen5-bundle.sh" pack "$bundle" "$work/expected.tsv" "$work/shallow-product"
    archive=$(sed -n 's/^digest=//p' "$GITHUB_OUTPUT")
    identity_sha=$(sed -n 's/^identity_digest=//p' "$GITHUB_OUTPUT")
    mkdir "$work/capability-stop"
    export REAL_CC=$(command -v cc)
    cat > "$work/capability-stop/cc" <<'CC'
#!/usr/bin/env bash
set -euo pipefail
for argument; do
    if [[ "$argument" == */zen5-capabilities.c ]]; then
        printf '#!/bin/sh\nexit 73\n' > "${@: -1}"
        chmod 755 "${@: -1}"
        exit 0
    fi
done
exec "$REAL_CC" "$@"
CC
    chmod 755 "$work/capability-stop/cc"
    status=0
    PATH="$work/capability-stop:$PATH" bash "$root/tools/ci/zen5-bundle.sh" install-runtime "$work/shallow-product" \
        "$archive" "$identity_sha" "$work/shallow-installed" "$work/shallow" "$work/shallow-runtime" || status=$?
    test "$status" -eq 73 && test "$(git -C "$work/shallow-runtime/base" rev-parse HEAD)" = "$base" || fail 'shallow comparison did not reach admission'
    test ! -e "$FIXTURE_EXECUTION" && test ! -e "$work/shallow-runtime/runtime.sha256" || fail 'failed activation executed or published a runtime'

    mkdir "$work/full-volume" "$work/mount-fixture"
    export FIXTURE_FULL_VOLUME="$work/full-volume" REAL_DF REAL_AWK
    REAL_DF=$(command -v df)
    REAL_AWK=$(command -v awk)
    cat > "$work/mount-fixture/df" <<'DF'
#!/usr/bin/env bash
case "${@: -1}" in
    "${FIXTURE_FULL_VOLUME:-}"|"${FIXTURE_FULL_SPOOL:-}"/zen5-transport.*) printf 'Avail\n0\n' ;;
    /tmp) printf 'Avail\n20000000000\n' ;;
    *) exec "$REAL_DF" "$@" ;;
esac
DF
    cat > "$work/mount-fixture/awk" <<'AWK'
#!/usr/bin/env bash
if [[ "${@: -1}" == /proc/meminfo ]]; then
    printf '%s\n' "${FIXTURE_AVAILABLE_MEMORY:-16000000000}"
else
    exec "$REAL_AWK" "$@"
fi
AWK
    cat > "$work/mount-fixture/findmnt" <<'FINDMNT'
#!/bin/sh
printf 'tmpfs %s\n' "${FIXTURE_MOUNT_OPTIONS:-rw,nosuid,nodev}"
FINDMNT
    chmod +x "$work/mount-fixture/"*
    git clone --quiet --depth=1 "file://$work/upstream" "$work/shallow-alternate"
    arguments=("$work/shallow-product" "$archive" "$identity_sha" "$work/full-volume/installed"
        "$work/shallow-alternate" "$work/alternate-runtime")
    reject 'alternate runtime staging must allow executable mapping' env PATH="$work/mount-fixture:$PATH" \
        FIXTURE_MOUNT_OPTIONS=rw,noexec bash "$root/tools/ci/zen5-bundle.sh" install-runtime "${arguments[@]}"
    grep -q 'requires an executable tmpfs' "$work/log" || fail 'installer did not report the mount requirement'
    reject 'alternate runtime staging needs memory headroom' env PATH="$work/mount-fixture:$PATH" \
        FIXTURE_AVAILABLE_MEMORY=0 bash "$root/tools/ci/zen5-bundle.sh" install-runtime "${arguments[@]}"
    grep -q 'insufficient available memory' "$work/log" || fail 'installer did not report the memory requirement'
    status=0
    PATH="$work/mount-fixture:$work/capability-stop:$PATH" bash "$root/tools/ci/zen5-bundle.sh" install-runtime \
        "${arguments[@]}" > "$work/log" 2>&1 || status=$?
    staging=$(sed -n 's/^zen5-bundle: using job-owned runtime staging at //p' "$work/log")
    test "$status" -eq 73 && test "$(git -C "$work/alternate-runtime/base" rev-parse HEAD)" = "$base" || { cat "$work/log"; fail 'alternate staging did not reach admission'; }
    [[ "$staging" == /tmp/buster-zen5-runtime.* && ! -e "$staging" && ! -e "$work/full-volume/installed" ]] ||
        fail 'failed alternate staging left installation files behind'
)
checks=$((checks + 4))
# The GitHub ZIP transport must assemble multiple ranges in byte order and
# publish only the two expected entries, without extracting names from the ZIP.
mkdir "$work/transport-bin" "$work/transport-source"
cat > "$work/transport-bin/gh" <<'GITHUB'
#!/usr/bin/env bash
set -euo pipefail
endpoint=repos/buster14a/buster/actions
if [[ "$*" == "api $endpoint/runs/42/artifacts?name=zen5-bundle-42-1&per_page=2" ]]; then
    cat "$FIXTURE_ARTIFACT_METADATA"
elif [[ $# -eq 4 && "$1" == api && "$2" == -H && "$4" == "$endpoint/artifacts/142/zip" ]]; then
    [[ "$3" =~ ^Range:\ bytes=([0-9]+)-([0-9]+)$ ]]
    start=${BASH_REMATCH[1]} end=${BASH_REMATCH[2]}
    count=$((end - start + 1 - ${FIXTURE_SHORT_RANGE:-0}))
    dd if="$FIXTURE_ARTIFACT_ZIP" iflag=skip_bytes,count_bytes bs=1M skip="$start" count="$count" status=none
else
    exit 2
fi
GITHUB
chmod +x "$work/transport-bin/gh"
cp -- "$work/product/"* "$work/transport-source/"
truncate -s "$((24 * 1024 * 1024 + 97))" "$work/transport-source/bundle.tar.zst"
printf 'last range\n' >> "$work/transport-source/bundle.tar.zst"
export FIXTURE_ARTIFACT_ZIP="$work/artifact.zip" FIXTURE_ARTIFACT_METADATA="$work/artifacts.json"
export GITHUB_REPOSITORY=buster14a/buster
transport=(env PATH="$work/transport-bin:$PATH" bash "$root/tools/ci/zen5-bundle.sh" download)
artifact_metadata()
{
    jq -n --arg sha "$head" --arg digest "sha256:$(sha256sum < "$FIXTURE_ARTIFACT_ZIP" | cut -c 1-64)" \
        --argjson size "$(stat -c %s "$FIXTURE_ARTIFACT_ZIP")" \
        '{artifacts:[{id:142, name:"zen5-bundle-42-1", expired:false, size_in_bytes:$size, digest:$digest,
            workflow_run:{id:42, repository_id:1421805693, head_repository_id:1421805693, head_sha:$sha}}]}' > "$FIXTURE_ARTIFACT_METADATA"
}
(cd "$work/transport-source" && zip -0q "$FIXTURE_ARTIFACT_ZIP" bundle.tar.zst identity.tsv)
artifact_metadata
reject 'download needs available space before requesting ranges' env PATH="$work/no-space-bin:$work/transport-bin:$PATH" \
    bash "$root/tools/ci/zen5-bundle.sh" download zen5-bundle-42-1 "$work/refused"
grep -q 'staging needs .* bytes including runner headroom' "$work/log" || fail 'transport did not report the space requirement'
accept 'multi-range ZIP transport' "${transport[@]}" zen5-bundle-42-1 "$work/downloaded"
accept 'ordered range assembly' cmp -- "$work/transport-source/bundle.tar.zst" "$work/downloaded/bundle.tar.zst"
accept 'transport preserves identity' cmp -- "$work/transport-source/identity.tsv" "$work/downloaded/identity.tsv"
alternate_transport=(env PATH="$work/shallow-regression/mount-fixture:$work/transport-bin:$PATH"
    REAL_DF="$(command -v df)" REAL_AWK="$(command -v awk)" FIXTURE_FULL_SPOOL="$RUNNER_TEMP"
    FIXTURE_MOUNT_OPTIONS=rw,noexec bash "$root/tools/ci/zen5-bundle.sh" download)
accept 'ZIP transfer uses data-only tmpfs when runner staging is full' "${alternate_transport[@]}" zen5-bundle-42-1 "$work/alternate-download"
staging=$(sed -n 's/^zen5-bundle: using job-owned transfer staging at //p' "$work/log")
[[ "$staging" == /tmp/buster-zen5-transfer.* && ! -e "$staging" ]] || fail 'ZIP transfer left temporary staging behind'
accept 'alternate ZIP assembly preserves the compressed archive' cmp -- "$work/transport-source/bundle.tar.zst" "$work/alternate-download/bundle.tar.zst"
accept 'alternate ZIP assembly preserves identity' cmp -- "$work/transport-source/identity.tsv" "$work/alternate-download/identity.tsv"
reject 'alternate ZIP staging needs enough memory' env FIXTURE_AVAILABLE_MEMORY=0 "${alternate_transport[@]}" zen5-bundle-42-1 "$work/refused"
grep -q 'insufficient available memory for transfer staging' "$work/log" || fail 'transport did not report the memory requirement'
reject 'short range' env FIXTURE_SHORT_RANGE=1 "${transport[@]}" zen5-bundle-42-1 "$work/refused"
reject 'ZIP from different source' env GITHUB_SHA="$base" "${transport[@]}" zen5-bundle-42-1 "$work/refused"
reject 'ZIP from another run' "${transport[@]}" zen5-bundle-43-1 "$work/refused"
jq --arg digest "sha256:$digest" '.artifacts[0].digest = $digest' "$FIXTURE_ARTIFACT_METADATA" > "$work/wrong.json"
reject 'ZIP digest mismatch' env FIXTURE_ARTIFACT_METADATA="$work/wrong.json" "${transport[@]}" zen5-bundle-42-1 "$work/refused"
printf unexpected > "$work/transport-source/extra"
(cd "$work/transport-source" && zip -0q "$FIXTURE_ARTIFACT_ZIP" extra)
artifact_metadata
reject 'unexpected ZIP entry' "${transport[@]}" zen5-bundle-42-1 "$work/refused"
test ! -e "$work/refused" && test -z "$(find "$RUNNER_TEMP" -name 'zen5-transport.*' -print -quit)" || fail 'failed transport left a download'
pass
# Repack a bad payload with a matching outer digest so that the consumer must use
# the inner manifest and archive grammar, rather than only trusting transport bytes.
mkdir -p "$work/edited" "$work/corrupt-product"
zstd -q -d "$work/product/bundle.tar.zst" -o "$work/product.tar"
tar -xf "$work/product.tar" -C "$work/edited"
printf changed >> "$work/edited/bundle/head/build/compiler"
tar --format=ustar --hard-dereference -C "$work/edited" -cf "$work/corrupt.tar" bundle
zstd -q "$work/corrupt.tar" -o "$work/corrupt-product/bundle.tar.zst"
cp "$work/product/identity.tsv" "$work/corrupt-product/identity.tsv"
corrupt_digest=$(sha256sum < "$work/corrupt-product/bundle.tar.zst" | cut -c 1-64)
reject 'corrupt payload with valid outer digest' bash "$root/tools/ci/zen5-bundle.sh" install "$work/corrupt-product" "$corrupt_digest" "$identity_digest" "$work/refused"
test ! -e "$work/refused" && test -z "$(find "$work" -maxdepth 1 -name '.zen5-installation.*' -print -quit)" || fail 'failed inner verification left an installation'
ln -s /etc/passwd "$work/edited/bundle/link"
tar --format=ustar -C "$work/edited" -cf "$work/linked.tar" bundle
zstd -q -f "$work/linked.tar" -o "$work/corrupt-product/bundle.tar.zst"
corrupt_digest=$(sha256sum < "$work/corrupt-product/bundle.tar.zst" | cut -c 1-64)
reject 'linked payload with valid outer digest' bash "$root/tools/ci/zen5-bundle.sh" install "$work/corrupt-product" "$corrupt_digest" "$identity_digest" "$work/refused"
test ! -e "$work/refused" && test ! -e "$FIXTURE_EXECUTION" || fail 'bad archive was installed or executed'
pass
fixture
reject 'existing product destination' bash "$root/tools/ci/zen5-bundle.sh" pack "$bundle" "$work/expected.tsv" "$work/product"
fixture
rm "$bundle/head/build/compiler"
: > "$GITHUB_OUTPUT"
reject 'partial producer tree' bash "$root/tools/ci/zen5-bundle.sh" pack "$bundle" "$work/expected.tsv" "$work/partial"
test ! -e "$work/partial" && test ! -s "$GITHUB_OUTPUT" || fail 'failed pack published a partial bundle'
test -z "$(find "$work" -maxdepth 1 -name '.zen5-publication.*' -print -quit)" || fail 'failed pack left its publication directory'
pass

# A compressor blocked after creating output is cancelled, proving that neither
# temporary compressed bytes nor a successful producer output can escape the barrier.
mkdir -p "$work/block-bin"
cat > "$work/block-bin/zstd" <<'BLOCK'
#!/usr/bin/env bash
set -euo pipefail
while [ "$#" -gt 0 ]; do
    if [ "$1" = -o ]; then printf incomplete > "$2"; break; fi
    shift
done
printf ready > "${FIXTURE_READY:?}"
sleep 60
BLOCK
chmod +x "$work/block-bin/zstd"
fixture
: > "$GITHUB_OUTPUT"
PATH="$work/block-bin:$PATH" FIXTURE_READY="$work/ready" bash "$root/tools/ci/zen5-bundle.sh" pack "$bundle" "$work/expected.tsv" "$work/cancelled" > "$work/cancel.log" 2>&1 &
pack_pid=$!
ready=false
for ((waits=0; waits<200; waits++)); do
    if [ -f "$work/ready" ]; then ready=true; break; fi
    if ! kill -0 "$pack_pid" 2>/dev/null; then break; fi
    sleep 0.05
done
if [ "$ready" != true ]; then cat "$work/cancel.log"; kill -TERM "$pack_pid" 2>/dev/null || true; wait "$pack_pid" || true; fail 'compressor never reached cancellation rendezvous'; fi
kill -TERM "$pack_pid"
if wait "$pack_pid"; then fail 'cancelled pack returned success'; fi
test ! -e "$work/cancelled" && test ! -s "$GITHUB_OUTPUT" || fail 'cancelled pack published a product'
test -z "$(find "$work" -maxdepth 1 -name '.zen5-publication.*' -print -quit)" || fail 'cancelled pack left its publication directory'
pass

printf 'measurement-bundle fixture: %u checks passed\n' "$checks"
