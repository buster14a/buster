#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Hosted preparation and fail-closed transport and installation of measurement inputs (#2035).
# This is separate from the vector correctness product. See docs/ci-builds.md.
set -euo pipefail
shopt -s inherit_errexit
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
source_root=$root
work=''
child=''
build_directory=''
publication=''
tmpfs_staging=''
staging_headroom=$((64 * 1024 * 1024))

die()
{
    printf 'zen5-bundle: %s\n' "$*" >&2
    exit 1
}

finish()
{
    local status=$?
    trap - EXIT
    # The barrier publishes this handle before spawning its builds. Recover it even when a signal arrived between
    # the barrier's return and prepare()'s assignment; cleanup is idempotent after a failed barrier.
    if [ -z "$build_directory" ] && [ -n "$work" ] && [ -f "$work/build.output" ]; then
        build_directory=$(sed -n 's/^directory=//p' "$work/build.output")
    fi
    if [ -n "$build_directory" ]; then
        bash "$root/tools/ci/build-benchmarks.sh" --source-root "$source_root" cleanup "$build_directory" || status=1
    fi
    if [ -n "$work" ]; then rm -rf -- "$work"; fi
    if [ -n "$publication" ]; then rm -rf -- "$publication"; fi
    if [ -n "$tmpfs_staging" ]; then rm -rf -- "$tmpfs_staging"; fi
    exit "$status"
}

stop()
{
    local pid
    trap '' INT TERM HUP
    # jobs tracks the launch/assignment interval too, when run() has started the child but not assigned $child yet.
    for pid in $(jobs -pr); do kill -TERM -- "-$pid" 2>/dev/null || true; done
    wait || true
    exit "$1"
}
trap finish EXIT
trap 'stop 130' INT
trap 'stop 143' TERM
trap 'stop 129' HUP

# The build barrier supervises its descendants. Wait for it before cleaning its source tree, including cancellation.
run()
{
    local status=0
    set -m
    "$@" &
    child=$!
    set +m
    wait "$child" || status=$?
    child=''
    return "$status"
}

hash()
{
    sha256sum < "$1" | cut -c 1-64
}

available_space()
{
    local path=$1 available
    available=$(df -B1 --output=avail -- "$path" | awk 'NR == 2 { print $1 }')
    [[ "$available" =~ ^[0-9]+$ ]] || die "could not read available space for $path"
    printf '%s\n' "$available"
}

check_space()
{
    local path=$1 bytes=$2 available
    # Keep space for the runner's logs and cleanup when staging files on its volume.
    local required=$((bytes + staging_headroom))
    available=$(available_space "$path")
    (( available >= required )) || die "$path has $available free bytes; staging needs $required bytes including runner headroom"
}

check_staging_space()
{
    local spool=$1 spool_bytes=$2 destination=$3 destination_bytes=$4 spool_device destination_device
    spool_device=$(stat -c %d -- "$spool")
    destination_device=$(stat -c %d -- "$destination")
    if [ "$spool_device" = "$destination_device" ]; then
        check_space "$spool" "$((spool_bytes + destination_bytes))"
    else
        check_space "$spool" "$spool_bytes"
        check_space "$destination" "$destination_bytes"
    fi
}

stage_on_tmpfs()
{
    local purpose=$1 bytes=$2 filesystem options memory
    if ! read -r filesystem options < <(findmnt -rn -o FSTYPE,OPTIONS --target /tmp) ||
        [[ "$filesystem" != tmpfs ]]; then
        die 'alternate bundle staging requires tmpfs at /tmp'
    fi
    if [[ "$purpose" == runtime && ",$options," == *,noexec,* ]]; then
        die 'alternate runtime staging requires an executable tmpfs at /tmp'
    fi
    check_space /tmp "$bytes"
    memory=$(awk '/^MemAvailable:/ { printf "%.0f\n", $2 * 1024 }' /proc/meminfo)
    [[ "$memory" =~ ^[0-9]+$ ]] || die 'could not read memory available for runtime staging'
    # Keep memory available to the runner and the host during bundle staging.
    (( memory >= bytes + staging_headroom + 4 * 1024 * 1024 * 1024 )) || die "insufficient available memory for $purpose staging on /tmp"
    tmpfs_staging=$(mktemp -d "/tmp/buster-zen5-$purpose.XXXXXXXX")
    printf 'zen5-bundle: using job-owned %s staging at %s\n' "$purpose" "$tmpfs_staging" >&2
}

field()
{
    local value
    value=$(awk -F '\t' -v key="$2" '$1 == key { print $2; count++ } END { if (count != 1) exit 1 }' "$1") || die "missing or duplicate identity field $2"
    printf '%s\n' "$value"
}

helper()
{
    if [ -z "$work" ]; then work=$(mktemp -d "${RUNNER_TEMP:-/tmp}/zen5-bundle.XXXXXXXX"); fi
    if [ ! -x "$work/measurement-bundle" ]; then
        cc -std=c17 -O2 -Wall -Wextra -Werror "$root/tools/ci/measurement-bundle.c" -o "$work/measurement-bundle"
    fi
    "$work/measurement-bundle" "$@"
}

# Content, paths and executable bits of a closed regular-file tree. The final manifest additionally checks the
# entire bundle, including these records. Pin this value BEFORE building; then prove the inputs stayed unchanged.
tree_hash()
{
    helper tree-digest "$1"
}

normalize()
{
    # No symlink or hardlink interpretation is left to the receiving host. Dereference only trusted producer inputs.
    local source=$1 destination=$2
    mkdir -p -- "$destination"
    cp -RL --preserve=mode,timestamps -- "$source/." "$destination/"
    find "$destination" -type d -exec chmod 0755 {} +
    find "$destination" -type f -perm /111 -exec chmod 0755 {} +
    find "$destination" -type f ! -perm /111 -exec chmod 0644 {} +
    test -z "$(find "$destination" ! -type f ! -type d -print -quit)" || die "unsupported input file in $source"
}

snapshot_sysroot()
{
    local destination=$1 record=$2 triple version package file relative
    triple=$(gcc -dumpmachine)
    version=$(gcc -dumpversion)
    [[ "$triple" == x86_64-linux-gnu && "$version" =~ ^[0-9]+$ ]] || die "unsupported hosted GCC sysroot: $triple/$version"
    mkdir -p "$destination/usr/include" "$destination/usr/lib/gcc/$triple" "$record/licenses"
    local gcc_source="/usr/lib/gcc/$triple/$version" gcc_destination="$destination/usr/lib/gcc/$triple/$version"
    mkdir -p "$gcc_destination"
    for file in crtbegin.o crtbeginS.o crtbeginT.o crtend.o crtendS.o libgcc.a libgcc_eh.a; do
        cp -L -- "$gcc_source/$file" "$gcc_destination/$file"
    done
    normalize "$gcc_source/include" "$gcc_destination/include"
    if [ -d "$gcc_source/include-fixed" ]; then normalize "$gcc_source/include-fixed" "$gcc_destination/include-fixed"; fi
    # These packages own C headers, libc's static archives/linker scripts and startup files. Do not copy unrelated
    # hosted SDKs from all of /usr/include. GCC's prefix above
    # supplies libgcc and its startfiles. Resolve and freeze the complete content before either revision is built.
    dpkg-query -W -f '${Package}\t${Version}\t${Architecture}\n' libc6 libc6-dev linux-libc-dev "libgcc-$version-dev" > "$record/sysroot-packages.tsv"
    for package in libc6-dev linux-libc-dev; do
        dpkg-query -L "$package" > "$work/$package.files"
        while IFS= read -r file; do
            if [ -f "$file" ]; then
                relative=${file#/}
                mkdir -p -- "$destination/$(dirname -- "$relative")"
                cp -L -- "$file" "$destination/$relative"
            fi
        done < "$work/$package.files"
    done
    for package in libc6 libc6-dev linux-libc-dev "libgcc-$version-dev"; do
        if [ -d "/usr/share/doc/$package" ]; then
            normalize "/usr/share/doc/$package" "$record/licenses/$package"
        fi
    done
    find "$destination" -type f -exec chmod 0644 {} +
    test -f "$destination/usr/include/stdio.h"
    test -f "$destination/usr/lib/$triple/libc.a"
    test -f "$destination/usr/lib/gcc/$triple/$version/libgcc.a"
}

snapshot_oracle()
{
    local oracle=$1 destination=$2 listing path name loader=''
    mkdir -p "$destination/bin" "$destination/lib" "$destination/licenses"
    cp -- "$oracle" "$destination/bin/oracle"
    listing=$(ldd "$oracle")
    ! grep -q 'not found' <<< "$listing" || die "oracle runtime closure is incomplete"
    printf '%s\n' "$listing" > "$destination/libraries.txt"
    while IFS= read -r path; do
        [ -f "$path" ] || die "missing oracle library $path"
        name=${path##*/}
        if [ -f "$destination/lib/$name" ]; then
            cmp -s -- "$path" "$destination/lib/$name" || die "ambiguous runtime name $name"
        else
            cp -L -- "$path" "$destination/lib/$name"
        fi
        case "$name" in ld-linux-x86-64.so.2) loader=$path ;; esac
        # Retain the package's distribution notices beside every system library copied into the handoff.
        package=$(dpkg-query -S "$(realpath "$path")" 2>/dev/null | sed -n '1s/: \/.*//p' || true)
        if [ -n "$package" ] && [ -d "/usr/share/doc/${package%%:*}" ]; then
            normalize "/usr/share/doc/${package%%:*}" "$destination/licenses/${package%%:*}"
        fi
    done < <(awk '/=> \// { print $3 } /^[[:space:]]*\// { print $1 }' <<< "$listing" | LC_ALL=C sort -u)
    [ -n "$loader" ] || die "oracle has no known x86-64 ELF interpreter"
    cp -L -- "$loader" "$destination/bin/loader"
    chmod 0755 "$destination/bin/oracle" "$destination/bin/loader"
}

snapshot_revision()
{
    local source=$1 side=$2 destination=$3 placements=$4 binary tree shift
    mkdir -p "$destination/$side/build"
    git -C "$source" archive --format=tar HEAD | tar -xf - -C "$destination/$side"
    test -z "$(find "$destination/$side" ! -type f ! -type d -print -quit)" || die "source archive has non-regular resources"
    binary=$(cd "$source" && ./build.sh print-output --config Release)
    tree=$(dirname -- "$(dirname -- "$binary")")
    # This inventory item reads Ninja's live dependency graph. Run the existing check on the producer's
    # intact build tree with a generic tool, before relocation. It inspects the target binary's path without running it.
    run cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic \
        "$source/tools/ci/build_regression.c" -o "$work/ownership-$side"
    run bash -c 'cd -- "$1" && exec "$2" --ownership-only "$3"' bash \
        "$source" "$work/ownership-$side" "$binary" > "$work/ownership-$side.log" 2>&1 || {
        cat -- "$work/ownership-$side.log" >&2
        die "$side unity fixture ownership check failed"
    }
    { printf 'passed\n'; cat -- "$work/ownership-$side.log"; } > "$destination/records/$side-ownership"
    cp -- "$binary" "$destination/$side/build/compiler"
    chmod 0755 "$destination/$side/build/compiler"
    cp -- "$tree/build.sh.configuration" "$destination/records/$side-configuration"
    (cd "$source" && ./build.sh print-compile-flags --config Release) | tr '\0' '\n' > "$destination/records/$side-flags"
    grep -Fxq -- "--sysroot=$BUSTER_SYSROOT" "$destination/records/$side-flags" || die "$side did not honor the explicit sysroot"
    grep -Fxq -- "--gcc-toolchain=$BUSTER_GCC_TOOLCHAIN" "$destination/records/$side-flags" || die "$side did not honor the GCC prefix"
    grep -Fxq -- '-march=znver5' "$destination/records/$side-flags" || die "$side did not select znver5"
    ! grep -Eq -- '^-march=native$|^-mtune=native$' "$destination/records/$side-flags" || die "native host flags are not transferable"
    clang --target=x86_64-unknown-linux-gnu --sysroot="$BUSTER_SYSROOT" --gcc-toolchain="$BUSTER_GCC_TOOLCHAIN" \
        -march=znver5 -dM -E -x c /dev/null | LC_ALL=C sort > "$destination/records/$side-target"
    clang --target=x86_64-unknown-linux-gnu --sysroot="$BUSTER_SYSROOT" --gcc-toolchain="$BUSTER_GCC_TOOLCHAIN" \
        -march=znver5 -fwrapv -funsigned-char -dM -E -x c /dev/null > "$destination/$side/build/predefines.h"
    local -a targets=(compiler)
    if [ "$placements" != none ]; then targets+=(shifts); fi
    ninja -C "$tree" -f build-Release.ninja -t commands "${targets[@]}" > "$destination/records/$side-link-inputs"
    grep -Fq -- "--sysroot=$BUSTER_SYSROOT" "$destination/records/$side-link-inputs" || die "$side has no recorded sysroot link"
    # Generated IR, split maps, linker scripts, object inputs and build-time probes are identified too. They are
    # not runtime resources, so retain their complete content inventory instead of transporting the build tree.
    (cd "$tree" && find . -type f ! -name '.ninja_log' ! -name '.ninja_deps' -print0 | LC_ALL=C sort -z |
        xargs -0 -r -n 64 sha256sum) > "$destination/records/$side-generated-inputs.sha256"
    cp -- "$tree/CMakeCache.txt" "$destination/records/$side-cmake-cache"
    (cd "$source" && ./build.sh print-sources) | tr '\0' '\n' > "$destination/records/$side-sources"
    git -C "$source" rev-parse HEAD 'HEAD^{tree}' > "$destination/records/$side-source"
    if [ "$placements" != none ]; then
        mkdir "$destination/$side/build/placements"
        shifts=(0 16 32 48)
        if [ "$placements" = legacy ]; then shifts=(0 1088 2112 3136); fi
        placement_side=head
        if [ "$side" = base ]; then placement_side=main; fi
        for shift in "${shifts[@]}"; do
            cp -- "$build_directory/$placement_side/compiler-$shift" "$destination/$side/build/placements/compiler-$shift"
            chmod 0755 "$destination/$side/build/placements/compiler-$shift"
        done
    fi
}

pack()
{
    local bundle=$1 identity=$2 output=$3 parent archive_digest identity_digest
    test ! -e "$output" && test ! -L "$output" || die "output already exists: $output"
    parent=$(dirname -- "$output")
    mkdir -p -- "$parent"
    publication=$(mktemp -d "$parent/.zen5-publication.XXXXXXXX")
    helper seal "$bundle" "$identity"
    helper verify "$bundle" "$identity"
    # ustar has a deliberately small, unambiguous archive grammar. The C reader rejects links, duplicates, escaping
    # paths, special entries and extensions before a consumer invokes tar. No executable runs while packing.
    run tar --format=ustar --hard-dereference --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 \
        -C "$(dirname -- "$bundle")" -cf "$work/bundle.tar" "$(basename -- "$bundle")"
    helper archive "$work/bundle.tar"
    run zstd -q -T0 -3 "$work/bundle.tar" -o "$publication/bundle.tar.zst"
    cp -- "$identity" "$publication/identity.tsv"
    archive_digest=$(hash "$publication/bundle.tar.zst")
    identity_digest=$(hash "$publication/identity.tsv")
    mv -T -- "$publication" "$output"
    publication=''
    # This is the only success publication. Upload steps must require this step's success, including cancellation.
    {
        printf 'digest=%s\nidentity_digest=%s\n' "$archive_digest" "$identity_digest"
        printf 'producer_attempt=%s\n' "$(field "$identity" attempt)"
    } >> "${GITHUB_OUTPUT:?}"
}

prepare()
{
    local output=$1 base=$2 checker=$3 tier1=$4 bundle head head_tree base_tree=none hosted version build_tools
    local toolchain_digest sysroot_digest placements=none started=$SECONDS build_started build_seconds
    : "${RUNNER_TEMP:?}" "${GITHUB_RUN_ID:?}" "${GITHUB_RUN_ATTEMPT:?}" "${GITHUB_REPOSITORY_ID:?}" "${GITHUB_SHA:?}"
    [[ "$GITHUB_REPOSITORY_ID" == 1421805693 && "$GITHUB_RUN_ID" =~ ^[1-9][0-9]*$ && "$GITHUB_RUN_ATTEMPT" =~ ^[1-9][0-9]*$ ]] || die 'invalid producer identity'
    [[ "$base" == none || "$base" =~ ^[0-9a-f]{40}$ ]] || die 'base must be a full commit or none'
    case "$checker:$tier1" in true:true|true:false|false:true|false:false) ;; *) die 'selectors must be explicit booleans' ;; esac
    if [ "$base" = none ]; then
        [ "$checker:$tier1" = false:false ] || die 'a comparison needs its base'
    else
        [ "$checker:$tier1" != false:false ] || die 'unused base requested'
    fi
    cd -- "$source_root"
    git diff --quiet HEAD -- || die 'producer source differs from its commit'
    head=$(git rev-parse HEAD)
    head_tree=$(git rev-parse 'HEAD^{tree}')
    [ "$head" = "${BUSTER_BUNDLE_HEAD:-$GITHUB_SHA}" ] || die 'producer is not the requested head'
    git show HEAD:build.sh | grep BUSTER_SYSROOT > /dev/null || die 'head predates the explicit sysroot build contract'
    if [ "$base" != none ]; then
        if ! git cat-file -e "$base^{commit}" 2>/dev/null; then
            run git fetch --no-tags --no-recurse-submodules --depth=1 origin "$base"
        fi
        base_tree=$(git rev-parse "$base^{tree}")
        git show "$base:build.sh" | grep BUSTER_SYSROOT > /dev/null || die 'base predates the explicit sysroot build contract'
    fi
    work=$(mktemp -d "$RUNNER_TEMP/zen5-bundle.XXXXXXXX")
    bundle="$work/bundle"
    mkdir -p "$bundle/records"
    # Install afresh from SHA-256-verified release archives. A modified installation with an unchanged lock file
    # must not silently become the toolchain for the measured product.
    : "${BUSTER_HOSTED_RELEASES:?}"
    hosted="$work/toolchain-install"
    run bash "$root/tools/ci/install-hosted-tools.sh" "$hosted"
    normalize "$hosted" "$bundle/toolchain"
    rm -rf -- "$hosted"
    version=$(bash "$root/tools/ci/hosted-release.sh" version llvm)
    build_tools=$(bash "$root/tools/ci/setup-build-tools.sh" "$bundle/toolchain/build-tools")
    export PATH="$bundle/toolchain/llvm-$version/bin:$build_tools:$PATH"
    export LD_LIBRARY_PATH="$bundle/toolchain/llvm-$version/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    export BUSTER_CLANG_RESOURCE_DIR="$bundle/toolchain/llvm-$version/lib/clang/23"
    test "$(clang -dumpversion)" = "$version"
    snapshot_sysroot "$bundle/sysroot" "$bundle/records"
    toolchain_digest=$(tree_hash "$bundle/toolchain")
    sysroot_digest=$(tree_hash "$bundle/sysroot")
    export BUSTER_HOST_ARCH=znver5 BUSTER_DEBUG_INFO=0 BUSTER_LINKER=lld BUSTER_BAKE=0 BUSTER_PGO=0
    export BUSTER_TOOLCHAIN=path BUSTER_SYSROOT="$bundle/sysroot" BUSTER_GCC_TOOLCHAIN="$bundle/sysroot/usr"
    export BUSTER_SANITIZER='' BUSTER_BUILD_DEFINES='' BUSTER_FUZZ_AVAILABLE=0 BUSTER_FUZZ_ENTRY='' BUSTER_SELF_BUILT='' BUSTER_SELF_COMPILER=''
    export BUSTER_PGO_TRAIN='' BUSTER_PGO_CORPUS='' BUSTER_CLANG_TIMING=off BUSTER_PARALLEL_CODEGEN=auto BUSTER_RELEASE_PARTS=0
    build_started=$SECONDS
    # Reuse the existing supervisor, base worktree and placement selection. Only table baking remains host-specific.
    local status=0
    run env GITHUB_ENV="$work/build.env" GITHUB_OUTPUT="$work/build.output" GITHUB_EVENT_NAME=workflow_dispatch \
        AB_CHECKER="$checker" AB_TIER1="$tier1" AB_BASE_SHA="${base/none/}" PAIRED_BASE="${base/none/}" \
        bash "$root/tools/ci/build-benchmarks.sh" --source-root "$source_root" || status=$?
    if [ -f "$work/build.output" ]; then build_directory=$(sed -n 's/^directory=//p' "$work/build.output"); fi
    [ "$status" -eq 0 ] || return "$status"
    build_seconds=$((SECONDS-build_started))
    git diff --quiet HEAD -- && [ "$(git rev-parse HEAD)" = "$head" ] || die 'head source changed while it was built'
    if [ "$base" != none ]; then
        git -C "$build_directory/base" diff --quiet HEAD -- && [ "$(git -C "$build_directory/base" rev-parse HEAD)" = "$base" ] || die 'base source changed while it was built'
    fi
    placements=$(sed -n 's/^BUSTER_CHECKER_PLACEMENTS=//p' "$work/build.env")
    snapshot_revision "$source_root" head "$bundle" "$placements"
    if [ "$base" != none ]; then snapshot_revision "$build_directory/base" base "$bundle" "$placements"; fi
    snapshot_oracle "$build_directory/preprocessor-pragma-oracle" "$bundle/oracle"
    run bash "$root/tools/ci/fetch-corpus.sh" "$bundle/corpus"
    run bash "$root/tools/ci/fetch-c-testsuite.sh" "$bundle/inputs/c-testsuite"
    run bash "$root/tools/ci/fetch-sqlite.sh" "$bundle/inputs/sqlite"
    run bash "$root/tools/ci/fetch-raddebugger.sh" "$bundle/inputs/raddebugger"
    # Existing reviewed harness pins; no new harness revision is admitted by this transport.
    local harness=a00d16e47b6f1090b8a0424ab0dd8cb4e6016713
    local tier1_harness=818cfbbc0be238da287c16d8e2a91fd7275cf228
    local program_harness=72f97e966723f5ef22318144344dee9619e603a3
    local program_directory=docs/measurements/generated-programs-2039-2026-12-02
    mkdir -p "$bundle/harness"
    run env BUSTER_CI_OFFLINE=0 bash "$root/tools/ci/fetch-performance.sh" "$harness" docs/measurements/x86-lengths-2026-10-23 "$work/lengths"
    normalize "$work/lengths/docs/measurements/x86-lengths-2026-10-23" "$bundle/harness/lengths"
    printf '%s\n' "$harness" > "$bundle/harness/REVISION"
    run env BUSTER_CI_OFFLINE=0 bash "$root/tools/ci/fetch-performance.sh" "$tier1_harness" docs/measurements/tier1-reciprocal-141-2026-11-01/9700x/lua "$work/tier1"
    normalize "$work/tier1/docs/measurements/tier1-reciprocal-141-2026-11-01/9700x/lua" "$bundle/harness/tier1"
    printf '%s\n' "$tier1_harness" > "$bundle/harness/tier1/REVISION"
    run env BUSTER_CI_OFFLINE=0 bash "$root/tools/ci/fetch-performance.sh" "$program_harness" "$program_directory" "$work/program-quality"
    normalize "$work/program-quality/$program_directory" "$bundle/harness/program-quality/$program_directory"
    printf '%s\n' "$program_harness" > "$bundle/harness/program-quality/REVISION"
    for source in c-testsuite sqlite raddebugger; do
        git -C "$bundle/inputs/$source" rev-parse HEAD > "$bundle/inputs/$source.REVISION"
        rm -rf -- "$bundle/inputs/$source/.git"
    done
    [ "$(tree_hash "$bundle/toolchain")" = "$toolchain_digest" ] || die 'toolchain changed during preparation'
    [ "$(tree_hash "$bundle/sysroot")" = "$sysroot_digest" ] || die 'sysroot changed during preparation'
    {
        printf 'format\tbuster-zen5-bundle-v1\nrepository\t%s\nrun\t%s\nattempt\t%s\n' "$GITHUB_REPOSITORY_ID" "$GITHUB_RUN_ID" "$GITHUB_RUN_ATTEMPT"
        printf 'head\t%s\nhead_tree\t%s\nbase\t%s\nbase_tree\t%s\nplacements\t%s\n' "$head" "$head_tree" "$base" "$base_tree" "$placements"
        printf 'target\tznver5\nconfig\tRelease\nbake\tdeferred\n'
        printf 'toolchain\t%s\nsysroot\t%s\nharness\t%s\n' "$toolchain_digest" "$sysroot_digest" "$harness"
        printf 'recipe\t%s\ncorpus\t%s\n' "$(hash "$root/tools/ci/zen5-bundle.sh")" '391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd'
    } > "$work/identity.tsv"
    {
        printf 'hosted_preparation_seconds\t%s\nhosted_build_seconds\t%s\n' "$((SECONDS-started))" "$build_seconds"
        printf 'producer_cpu\t%s\n' "$(sed -n 's/^model name[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo | head -n 1)"
        printf 'producer_image\t%s %s\n' "${ImageOS:-unknown}" "${ImageVersion:-unknown}"
        printf 'table_baking\tdeferred; target binaries never executed on producer\n'
    } > "$bundle/records/preparation.tsv"
    pack "$bundle" "$work/identity.tsv" "$output"
}

download_bundle()
{
    local name=$1 output=$2 artifact id size digest start end index
    local chunk=$((24 * 1024 * 1024))
    local spool parent zip spool_bytes required available
    local -a zip_names zip_read
    : "${GITHUB_REPOSITORY:?}" "${GITHUB_REPOSITORY_ID:?}" "${GITHUB_RUN_ID:?}" "${GITHUB_SHA:?}"
    [[ "$GITHUB_REPOSITORY" == buster14a/buster && "$GITHUB_REPOSITORY_ID" == 1421805693 && "$GITHUB_RUN_ID" =~ ^[1-9][0-9]{0,15}$ && "$name" =~ ^zen5-bundle-$GITHUB_RUN_ID-[1-9][0-9]*$ ]] || die 'invalid transport identity'
    test ! -e "$output" && test ! -L "$output" || die 'download destination already exists'
    work=$(mktemp -d "${RUNNER_TEMP:?}/zen5-transport.XXXXXXXX")
    run gh api "repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID/artifacts?name=$name&per_page=2" > "$work/artifacts.json" || die 'could not list the admitted artifact'
    artifact=$(jq -er --arg name "$name" --arg sha "$GITHUB_SHA" --arg run "$GITHUB_RUN_ID" --arg repository "$GITHUB_REPOSITORY_ID" '
        [.artifacts[] | select(.name == $name and .expired == false and
            (.workflow_run.id | tostring) == $run and (.workflow_run.repository_id | tostring) == $repository and
            (.workflow_run.head_repository_id | tostring) == $repository and .workflow_run.head_sha == $sha)] |
        if length == 1 then .[0] | [.id, .size_in_bytes, .digest] | @tsv else error("missing unique artifact for admitted run") end
    ' "$work/artifacts.json") || die 'admitted artifact is missing or ambiguous'
    IFS=$'\t' read -r id size digest <<< "$artifact"
    [[ "$id" =~ ^[1-9][0-9]*$ && "$size" =~ ^[1-9][0-9]{0,10}$ && "$digest" =~ ^sha256:[0-9a-f]{64}$ ]] || die 'artifact lacks its ID, byte size or ZIP digest'
    (( size <= 32 * 1024 * 1024 * 1024 )) || die 'artifact exceeds the archive size bound'
    parent=$(dirname -- "$output")
    mkdir -p -- "$parent"
    spool=$work
    spool_bytes=$((size + chunk))
    required=$spool_bytes
    if [ "$(stat -c %d -- "$spool")" = "$(stat -c %d -- "$parent")" ]; then
        required=$((required + size))
    fi
    available=$(available_space "$spool")
    if (( available < required + staging_headroom )); then
        # The ZIP and its extracted compressed archive coexist. Keep only the
        # verified download on the destination volume when both copies cannot fit.
        check_space "$parent" "$size"
        printf 'zen5-bundle: %s has %s free bytes; checking /tmp for transfer staging\n' "$spool" "$available" >&2
        stage_on_tmpfs transfer "$spool_bytes"
        spool=$tmpfs_staging
    fi
    check_staging_space "$spool" "$spool_bytes" "$parent" "$size"
    zip="$spool/artifact.zip"
    if command -v bsdtar > /dev/null; then
        zip_names=(bsdtar -tf "$zip")
        zip_read=(bsdtar -xOf "$zip")
    elif command -v unzip > /dev/null; then
        zip_names=(unzip -Z -1 "$zip")
        zip_read=(unzip -p "$zip")
    else
        die 'bsdtar or unzip is required for the GitHub artifact ZIP'
    fi
    for ((start = 0, index = 0; start < size; start += chunk, index++)); do
        end=$((start + chunk - 1))
        if (( end >= size )); then end=$((size - 1)); fi
        printf '%s %s %04d\n' "$start" "$end" "$index"
    done > "$work/ranges"
    # Each worker requests an exact range. The runner's bounded step and the existing process-group
    # supervision also cover the workers when the job is cancelled.
    run env BUSTER_ARTIFACT_ENDPOINT="repos/$GITHUB_REPOSITORY/actions/artifacts/$id/zip" BUSTER_ARTIFACT_PARTS="$spool" \
        xargs -P 16 -n 3 bash -euo pipefail -c '
            start=$1
            end=$2
            path="$BUSTER_ARTIFACT_PARTS/$3.part"
            expected=$((end - start + 1))
            if ! gh api -H "Range: bytes=$start-$end" "$BUSTER_ARTIFACT_ENDPOINT" 2> "$path.error" |
                 head -c "$((expected + 1))" > "$path" || [[ "$(stat -c %s "$path")" -ne "$expected" ]]; then
                printf "zen5-bundle: artifact range %s-%s failed or returned an incorrect size\n" "$start" "$end" >&2
                exit 1
            fi
        ' zen5-range < "$work/ranges" || die 'artifact ranges are incomplete'
    run bash -euo pipefail -c '
        zip=$1; shift
        for part; do
            cat -- "$part" >> "$zip"
            rm -- "$part"
        done
    ' zen5-assemble "$zip" "$spool"/*.part
    [ "$(hash "$zip")" = "${digest#sha256:}" ] || die 'reassembled ZIP differs from GitHub artifact digest'
    run "${zip_names[@]}" > "$work/listing" || die 'cannot read artifact ZIP inventory'
    LC_ALL=C sort "$work/listing" > "$work/names"
    cmp -s "$work/names" <(printf '%s\n' bundle.tar.zst identity.tsv) || die 'unexpected artifact ZIP inventory'
    publication=$(mktemp -d "$parent/.zen5-download.XXXXXXXX")
    run "${zip_read[@]}" bundle.tar.zst > "$publication/bundle.tar.zst" || die 'cannot read bundle archive from ZIP'
    run "${zip_read[@]}" identity.tsv > "$publication/identity.tsv" || die 'cannot read bundle identity from ZIP'
    mv -T -- "$publication" "$output"
    publication=''
}

install_bundle()
{
    local download=$1 digest=$2 identity_digest=$3 output=$4 started=$SECONDS tar_bytes parent available
    [[ "$digest" =~ ^[0-9a-f]{64}$ && "$identity_digest" =~ ^[0-9a-f]{64}$ ]] || die 'producer digests are required'
    test ! -e "$output" && test ! -L "$output" || die 'installation destination already exists'
    test -f "$download/bundle.tar.zst" && test -f "$download/identity.tsv" || die 'incomplete download'
    [ "$(hash "$download/bundle.tar.zst")" = "$digest" ] || die 'archive digest differs from successful producer output'
    [ "$(hash "$download/identity.tsv")" = "$identity_digest" ] || die 'identity digest differs from successful producer output'
    # These expected values come from the admitting workflow, not the downloaded artifact. A producer from another
    # run, attempt or head/base pair cannot satisfy the request even if its own contents are internally consistent.
    local key expected
    for key in repository run attempt head base; do
        case "$key" in
            repository) expected=${GITHUB_REPOSITORY_ID:?} ;;
            run) expected=${GITHUB_RUN_ID:?} ;;
            attempt) expected=${BUSTER_BUNDLE_ATTEMPT:?} ;;
            head) expected=${BUSTER_BUNDLE_HEAD:-${GITHUB_SHA:?}} ;;
            base) expected=${BUSTER_BUNDLE_BASE:?} ;;
        esac
        [ "$(field "$download/identity.tsv" "$key")" = "$expected" ] || die "bundle $key does not match the admitted request"
    done
    if [ -n "${BUSTER_BUNDLE_CHECKER:-}" ]; then
        case "$BUSTER_BUNDLE_CHECKER:$(field "$download/identity.tsv" placements)" in
            true:checker|true:legacy|false:none) ;;
            *) die 'bundle placements do not match the admitted request' ;;
        esac
    fi
    helper verify-identity "$download/identity.tsv"
    tar_bytes=$(LC_ALL=C zstd -lv -- "$download/bundle.tar.zst" 2> "$work/zstd-size.log" |
        sed -nE 's/^Decompressed Size: .* \(([0-9]+) B\)$/\1/p') || {
        cat -- "$work/zstd-size.log" >&2
        die 'could not read the decompressed bundle size'
    }
    [[ "$tar_bytes" =~ ^[1-9][0-9]{0,13}$ ]] || die 'bundle has no bounded decompressed size'
    parent=$(dirname -- "$output")
    mkdir -p -- "$parent"
    if [ "$#" -eq 6 ]; then
        available=$(available_space "$parent")
        if (( available < tar_bytes + staging_headroom )); then
            printf 'zen5-bundle: %s has %s free bytes; checking /tmp for runtime staging\n' "$parent" "$available" >&2
            stage_on_tmpfs runtime "$tar_bytes"
            parent=$tmpfs_staging
            output="$parent/installed"
        fi
    fi
    check_space "$parent" "$tar_bytes"
    # Validate the whole archive before writing anything from it. Both passes read
    # the already verified compressed file and never spool an unpacked tar to disk.
    run bash -euo pipefail -c '
        zstd -q -dc -- "$1" | "$2" archive - "$3"
    ' zen5-verify "$download/bundle.tar.zst" "$work/measurement-bundle" "$tar_bytes"
    publication=$(mktemp -d "$parent/.zen5-installation.XXXXXXXX")
    run bash -euo pipefail -c '
        zstd -q -dc -- "$1" | tar -xf - -C "$2" --ignore-zeros --no-same-owner --same-permissions
    ' zen5-extract "$download/bundle.tar.zst" "$publication"
    helper verify "$publication/bundle" "$download/identity.tsv"
    mv -T -- "$publication/bundle" "$output"
    rm -rf -- "$publication"
    publication=''
    printf 'verification_seconds\t%s\narchive_sha256\t%s\n' "$((SECONDS-started))" "$digest" > "$output.verification.tsv"
    # No incoming executable has run yet. The explicit qualification step owns capabilities, baking and warmup.
    if [ "$#" -eq 6 ]; then
        activate_verified "$output" "$5" "$6"
    else
        printf 'installed=%s\n' "$output" >> "${GITHUB_OUTPUT:?}"
    fi
}

activate_verified()
{
    local bundle=$1 head_root=$2 builds=$3 started=$SECONDS side revision placement path target offset baking_started baking_seconds
    local -a variants=(compiler) sides=(head) shifts=()
    local base placements
    base=$(field "$bundle/identity.tsv" base)
    placements=$(field "$bundle/identity.tsv" placements)
    local ownership
    ownership=$(head -n 1 "$bundle/records/head-ownership")
    [ "$ownership" = passed ] || die 'head build-tree ownership did not pass'
    if [ "$base" != none ]; then
        ownership=$(head -n 1 "$bundle/records/base-ownership")
        [ "$ownership" = passed ] || die 'base build-tree ownership did not pass'
    fi
    test -f "$bundle/inputs/raddebugger/src/raddbg/raddbg_main.c" && test -f "$bundle/inputs/raddebugger.REVISION" ||
        die 'missing prepared RAD Debugger resources'
    test -f "$bundle/harness/program-quality/docs/measurements/generated-programs-2039-2026-12-02/capture.c" ||
        die 'missing prepared generated-program harness'
    case "$placements" in
        none) ;;
        checker) shifts=(0 16 32 48) ;;
        legacy) shifts=(0 1088 2112 3136) ;;
    esac
    for offset in "${shifts[@]}"; do variants+=("placements/compiler-$offset"); done
    [ "$(git -C "$head_root" rev-parse HEAD 'HEAD^{tree}')" = "$(field "$bundle/identity.tsv" head)"$'\n'"$(field "$bundle/identity.tsv" head_tree)" ] ||
        die 'runtime checkout differs from the verified head'
    git -C "$head_root" diff --quiet HEAD -- || die 'runtime checkout is modified'
    local head_bytes runtime_bytes
    local -a resources=("$bundle/oracle" "$bundle/corpus" "$bundle/harness")
    if [ "$base" != none ]; then resources+=("$bundle/base"); fi
    head_bytes=$(du -s -B1 -- "$bundle/head/build" "$bundle/inputs" | awk '{ total += $1 } END { printf "%.0f\n", total }')
    runtime_bytes=$(du -s -B1 -- "${resources[@]}" | awk '{ total += $1 } END { printf "%.0f\n", total }')
    check_staging_space "$head_root" "$head_bytes" "$(dirname -- "$builds")" "$runtime_bytes"
    mkdir -- "$builds"
    if [ "$base" != none ]; then
        sides+=(base)
        git -C "$head_root" cat-file -e "$base^{commit}" 2>/dev/null ||
            run git -C "$head_root" fetch --no-tags --no-recurse-submodules --depth=1 origin "$base"
        # Only the Git metadata is needed here. The verified producer supplies the base's source and headers.
        run git -C "$head_root" worktree add --quiet --detach --no-checkout "$builds/base" "$base"
        cp -a -- "$bundle/base/." "$builds/base/"
        git -C "$builds/base" reset --quiet --mixed "$base"
        [ "$(git -C "$builds/base" rev-parse HEAD 'HEAD^{tree}')" = "$base"$'\n'"$(field "$bundle/identity.tsv" base_tree)" ] ||
            die 'runtime checkout differs from the verified base'
        git -C "$builds/base" diff --quiet HEAD -- || die 'runtime base resources differ from the verified checkout'
    fi
    mkdir "$builds/evidence" "$builds/provenance"
    cp -- "$bundle/identity.tsv" "$bundle/records/preparation.tsv" "$bundle.verification.tsv" "$builds/evidence/"
    cp -- "$bundle/records/head-ownership" "$builds/provenance/ownership"
    if [ "$base" != none ]; then cp -- "$bundle/records/base-ownership" "$builds/evidence/base-ownership"; fi
    cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic "$root/tools/ci/zen5-capabilities.c" -o "$work/capabilities"
    "$work/capabilities" > "$builds/evidence/capabilities.tsv"
    cc -std=c17 -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic "$root/tools/ci/build-budget.c" -o "$work/build-budget"
    baking_started=$SECONDS
    for side in "${sides[@]}"; do
        revision=$head_root
        if [ "$side" = base ]; then revision="$builds/base"; fi
        mkdir -p -- "$revision/build"
        cp -- "$bundle/$side/build/predefines.h" "$revision/build/predefines.h"
        for path in "${variants[@]}"; do
            target="$revision/build/$path"
            mkdir -p -- "$(dirname -- "$target")"
            run timeout --kill-after=5s 30s "$work/build-budget" single \
                env BUSTER_EXIT_HELPER=0 "$bundle/$side/build/$path" bake-tables "$target.baked"
            chmod 0755 "$target.baked"
            mv -T -- "$target.baked" "$target"
            run timeout --kill-after=5s 30s "$work/build-budget" single env BUSTER_EXIT_HELPER=0 taskset -c 2 "$target" test-baked-tables
        done
        if [ "$placements" != none ]; then
            placement=head
            if [ "$side" = base ]; then placement=main; fi
            ln -s -- "$revision/build/placements" "$builds/$placement"
        fi
    done
    baking_seconds=$((SECONDS-baking_started))
    cp -a -- "$bundle/oracle" "$bundle/corpus" "$bundle/harness" "$builds/"
    run bash "$root/tools/ci/zen5-qualify.sh" oracle "$builds/oracle" "$builds/evidence"
    cat > "$builds/preprocessor-pragma-oracle" <<'ORACLE'
#!/usr/bin/env bash
set -euo pipefail
oracle=$(dirname -- "$(realpath -- "$0")")/oracle
exec env -i "PATH=$PATH" LC_ALL=C "$oracle/bin/loader" --inhibit-cache --library-path "$oracle/lib" "$oracle/bin/oracle" "$@"
ORACLE
    chmod 0755 "$builds/preprocessor-pragma-oracle"
    run timeout --kill-after=5s 30s "$work/build-budget" single "$builds/preprocessor-pragma-oracle" --version
    for path in c-testsuite sqlite raddebugger; do
        cp -a -- "$bundle/inputs/$path" "$head_root/build/$path"
    done
    printf 'activation_seconds\t%s\nbaking_and_table_checks_seconds\t%s\n' "$((SECONDS-started))" "$baking_seconds" > "$builds/evidence/activation.tsv"
    cat -- "$bundle/records/preparation.tsv" "$bundle.verification.tsv" "$builds/evidence/activation.tsv"
    # Bind the derived binaries and runtime resources, including the independent archive and identity receipts.
    {
        find "$builds" -name .git -prune -o -type f -print0
        for path in "${variants[@]}" predefines.h; do printf '%s\0' "$head_root/build/$path"; done
        find "$head_root/build/c-testsuite" "$head_root/build/sqlite" "$head_root/build/raddebugger" -type f -print0
    } | LC_ALL=C sort -z | xargs -0 -r sha256sum -- > "$work/runtime.sha256"
    mv -T -- "$work/runtime.sha256" "$builds/runtime.sha256"
    local runtime_digest
    runtime_digest=$(hash "$builds/runtime.sha256")
    {
        printf 'runtime=%s\nruntime_digest=%s\n' "$builds" "$runtime_digest"
    } >> "${GITHUB_OUTPUT:?}"
    if [ -n "${GITHUB_ENV:-}" ]; then
        {
            printf 'BUSTER_COMPILER=%s/build/compiler\n' "$head_root"
            printf 'BUSTER_BENCHMARK_BUILDS=%s\nBUSTER_PPF_PRAGMA_ORACLE=%s/preprocessor-pragma-oracle\n' "$builds" "$builds"
            printf 'BUSTER_CHECKER_PLACEMENTS=%s\n' "$placements"
            printf 'BUSTER_CORPUS=%s/corpus\nBUSTER_BUNDLE_RUNTIME_DIGEST=%s\n' "$builds" "$runtime_digest"
        } >> "$GITHUB_ENV"
    fi
}

case "${1:-}" in
    sysroot) [ "$#" -eq 3 ]; work=$(mktemp -d "${RUNNER_TEMP:-/tmp}/zen5-sysroot.XXXXXXXX"); snapshot_sysroot "$2" "$3" ;;
    prepare) [ "$#" -eq 5 ] || [ "$#" -eq 6 ]; source_root=$(realpath "${6:-$root}"); prepare "$2" "$3" "$4" "$5" ;;
    pack) [ "$#" -eq 4 ]; pack "$2" "$3" "$4" ;;
    download) [ "$#" -eq 3 ]; download_bundle "$2" "$3" ;;
    install) [ "$#" -eq 5 ]; install_bundle "$2" "$3" "$4" "$5" ;;
    install-runtime) [ "$#" -eq 7 ]; install_bundle "$2" "$3" "$4" "$5" "$6" "$7" ;;
    verify-runtime)
        [ "$#" -eq 3 ]
        [[ "$3" =~ ^[0-9a-f]{64}$ && "$(hash "$2/runtime.sha256")" == "$3" ]] || die 'runtime manifest differs from the successful installation'
        sha256sum --check --status "$2/runtime.sha256" || die 'installed runtime changed or is incomplete'
        ;;
    *) echo 'usage: zen5-bundle.sh sysroot ROOT RECORD | prepare OUTPUT BASE|none CHECKER TIER1 [SOURCE_ROOT] | pack ROOT IDENTITY OUTPUT | download NAME OUTPUT | install DOWNLOAD DIGEST IDENTITY_DIGEST OUTPUT | install-runtime DOWNLOAD DIGEST IDENTITY_DIGEST OUTPUT HEAD_ROOT BUILDS | verify-runtime BUILDS DIGEST' >&2; exit 2 ;;
esac
