#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# A hosted correctness row's compiler, built once for the row's shards (#2032; docs/ci.md, "Shared row products").
# Run from the checkout's root, after tools/ci/setup-hosted.sh, with the row's BUSTER_* settings in the environment:
#
#   hosted-product.sh build                  Builds the external Clang pragma oracle, the clang server (status 77: none
#                                            for this toolchain, which fails on the hosted one) and the compiler, as each
#                                            shard did before, and exports their paths (GITHUB_ENV). A native row's
#                                            shards still run this themselves.
#   hosted-product.sh ownership              Runs the inventory's unity fixture ownership check on the build's tree,
#                                            the one check that reads the tree rather than the executable.
#   hosted-product.sh pack DIRECTORY         Packs what `build` built, with its identity, as DIRECTORY/product.tar.zst,
#                                            and writes its SHA-256 and size to GITHUB_OUTPUT (digest, bytes). Keeps
#                                            the product's identity and provenance in DIRECTORY/record and exports it as
#                                            BUSTER_PRODUCT, as an install does: a suite this runner runs next (a vector
#                                            configuration's item 1) reads its ownership check's pass there, since the
#                                            identity's `./build.sh configure` leaves the tree's build out of date.
#   hosted-product.sh install DIRECTORY DIGEST
#                                            A shard's side: DIRECTORY holds the downloaded artifact, product.tar.zst
#                                            alone. Checks its SHA-256 against DIGEST (the producer's job output, or for
#                                            a vector configuration the one its artifact's name holds), every file's
#                                            against the product's list, and the product's identity against this
#                                            checkout's and runner's, runs each executable once, and only then installs
#                                            them where `build` puts them and exports the same paths.
#
# Any difference fails the shard: nothing is rebuilt and nothing is fetched again, so a bad product stops the row
# rather than starting four builds. Only the explicit target is shared: BUSTER_HOST_ARCH=vector (#2033), host_isa.h's
# predicate, which only a runner whose probe qualifies executes: there, both sides run the vector draw's probe
# (BUSTER_VECTOR_PROBE, which tools/ci/vector-draw.sh builds with the target's flags) again, which must pass, and its
# answers are part of the identity. A native build is its runner's CPU's and is never packed or installed; the scalar
# host's x86-64 target, which every runner ran, is gone (#2924).
set -euo pipefail
# Scope the optional compiler launcher to building and verifying this product. Inventory and regression builds keep
# their usual clean compiler command.
export BUSTER_CI_OBJECT_LAUNCHER=${BUSTER_QUEUE_OBJECT_LAUNCHER:-}

shopt -s inherit_errexit

format='buster-hosted-product 1'
ownership_heading='== Check unity fixture ownership without rebuilding'

# On standard error, which the runner reads workflow commands from too, so that a failure inside a command
# substitution still shows.
die()
{
    printf '::error title=Shared compiler product::%s\n' "$*" >&2
    exit 1
}

summary()
{
    printf 'hosted-product: %s\n' "$*"
    if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
        printf -- '- %s\n' "$*" >> "$GITHUB_STEP_SUMMARY"
    fi
}

# Whether this runner runs the row's explicit vector target: when the row's probe, run again here, finds every feature
# the target uses (status 0 and every answer `yes`), which it prints.
portable()
{
    local answers status=0
    case "${BUSTER_HOST_ARCH:-native}" in
        vector)
            [ -n "${BUSTER_VECTOR_PROBE:-}" ] && [ -x "$BUSTER_VECTOR_PROBE" ] ||
                die "a vector product needs this runner's probe (BUSTER_VECTOR_PROBE), which the vector row's draw builds: '${BUSTER_VECTOR_PROBE:-}'"
            answers=$("$BUSTER_VECTOR_PROBE" 2>&1) || status=$?
            if [ "$status" -ne 0 ] || [ -z "$answers" ] || grep -qv $'\tyes$' <<< "$answers"; then
                printf '%s\n' "$answers" >&2
                die "this runner's CPU doesn't run the vector target (its probe: status $status), so it can't run or pack a vector product"
            fi
            ;;
        *) die "only the explicit vector target is shared between runners; BUSTER_HOST_ARCH=${BUSTER_HOST_ARCH:-native} is built on each item's own runner (#2032, #2924)" ;;
    esac
}

# The SHA-256 of a tree's files and symbolic links' targets, in a stable order: `file PATH` and `link PATH TARGET` lines
# and every file's hash, hashed in turn. Other kinds of entry fail.
tree_digest()
{
    (
        cd "$1"
        if [ -n "$(find . ! -type f ! -type l ! -type d -print -quit)" ]; then
            echo "hosted-product: $1 has entries that are neither files, links nor directories" >&2
            exit 1
        fi
        find . -type l -printf 'link\t%p\t%l\n' | LC_ALL=C sort
        find . -type f -print0 | xargs -0 -r -n 64 -P "$(nproc)" sha256sum | LC_ALL=C sort -k 2
    ) | sha256sum | cut -c 1-64
}

# Runs "$@", and reports its time on standard error.
timed()
{
    local start end
    start=$(date +%s%N)
    "$@"
    end=$(date +%s%N)
    printf 'hosted-product: %s %s took %s ms\n' "$1" "${2##*/}" "$(((end - start) / 1000000))" >&2
}

# The hosted toolchain's installation (tools/ci/install-hosted-tools.sh): the directory above the clang on PATH that
# holds the copy of hosted-tools.lock it was installed from. hosted_root prints it, or nothing for another toolchain;
# toolchain_root requires it.
hosted_root()
{
    local root
    root=$(cd "$(dirname "$(realpath "$(command -v clang)")")/../.." && pwd)
    if [ -f "$root/hosted-tools.lock" ]; then
        printf '%s\n' "$root"
    fi
}

toolchain_root()
{
    local root
    root=$(hosted_root)
    [ -n "$root" ] || die "the clang on PATH ($(realpath "$(command -v clang)")) is not the hosted toolchain's installation"
    printf '%s\n' "$root"
}

# The identity a product must share with the shard that runs it, which both sides compute with this function and
# compare byte for byte: what it was built from (the repository, run, commit and its tree, unmodified); how (build.sh's
# own record of the toolchain, tools and settings it configured with, and its descriptions of the flags and sources);
# for which target (its flags, build.sh's print-host-flags, and the host ISA's predefined macros with them, which
# host_isa.h must take: it refuses a target without every feature of the AVX-512 host's, #2924; for vector, the probe's
# answers on this runner, every feature `yes`); with which toolchain (every file of the hosted installation: clang, its
# resource directory and sanitizer runtimes, the linkers, libclang-cpp, CMake and Ninja); and what the product's
# executables load on this runner (ldd's resolution of each).
identity()
{
    local product=$1 out=$2 stamp file revision tree root toolchain
    local -a host_flags
    mkdir -p "$out"
    git diff --quiet HEAD -- || die "the checkout's tracked files differ from its commit"
    # Each value is assigned first, so that a failure stops the script rather than leaving a field empty on both sides.
    revision=$(git rev-parse HEAD)
    tree=$(git rev-parse 'HEAD^{tree}')
    mapfile -d '' -t host_flags < <(./build.sh print-host-flags)
    [ "${#host_flags[@]}" -gt 0 ] || die "build.sh gave no host target's flags"
    root=$(toolchain_root)
    toolchain=$(timed tree_digest "$root")
    {
        printf 'format\t%s\n' "$format"
        printf 'repository\t%s\n' "${GITHUB_REPOSITORY_ID:?}"
        printf 'run\t%s\n' "${GITHUB_RUN_ID:?}"
        printf 'revision\t%s\n' "$revision"
        printf 'tree\t%s\n' "$tree"
        printf 'row\t%s %s O%s\n' "$BUSTER_HOST_ARCH" "${BUSTER_SANITIZER:-none}" "${BUSTER_SANITIZER_OPTIMIZATION:-3}"
        printf 'host-flags\t%s\n' "${host_flags[*]}"
        printf 'toolchain\t%s\n' "$toolchain"
    } > "$out/summary"
    # build.sh's configuration record for these settings: it writes it when it configures the tree, the same text
    # whether the tree was built or only configured.
    ./build.sh configure 2> "$out/.configure.log" || { cat "$out/.configure.log" >&2; die "build.sh couldn't configure this row's tree"; }
    rm -f "$out/.configure.log"
    stamp="$(dirname "$(dirname "$(./build.sh print-output --config Release)")")/build.sh.configuration"
    cp -- "$stamp" "$out/configuration"
    ./build.sh print-compile-flags --config Release | tr '\0' '\n' > "$out/compile-flags"
    ./build.sh print-sanitizer-flags | tr '\0' '\n' > "$out/sanitizer-flags"
    ./build.sh print-sources | tr '\0' '\n' > "$out/sources"
    clang "${host_flags[@]}" -Isrc -dM -E -include src/buster/compiler/host_isa.h -x c /dev/null > "$out/.target" ||
        die "host_isa.h refuses the $BUSTER_HOST_ARCH target (${host_flags[*]})"
    LC_ALL=C sort "$out/.target" > "$out/target"
    rm -f -- "$out/.target"
    if [ "$BUSTER_HOST_ARCH" = vector ]; then
        "$BUSTER_VECTOR_PROBE" > "$out/probe"
    fi
    : > "$out/libraries"
    for file in "$product"/bin/*; do
        printf '%s:\n' "${file##*/}" >> "$out/libraries"
        # ldd exits 1 for a static executable, which it says.
        { ldd "$file" 2>&1 || true; } | sed -E 's/ \(0x[0-9a-f]+\)$//' >> "$out/libraries"
    done
    if grep -q 'not found' "$out/libraries"; then
        cat "$out/libraries" >&2
        die "a product's executable needs a library this runner doesn't have"
    fi
}

# Where the product was built: reported, not compared. The runner (`host`) is a shard's own anyway; its image, glibc
# and the Ubuntu archive's packages (`environment`, `packages`) can differ between a row's runners, as they could
# between its shards when each built its own compiler, and a shard reports where they do.
provenance()
{
    local out=$1
    mkdir -p "$out"
    {
        printf 'runner\t%s\n' "${RUNNER_NAME:-unknown}"
        printf 'cpu\t%s\n' "$(sed -n 's/^model name[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo | head -n 1)"
        printf 'cpus\t%s\n' "$(nproc)"
        printf 'kernel\t%s\n' "$(uname -r)"
    } > "$out/host"
    {
        printf 'image\t%s %s\n' "${ImageOS:-unknown}" "${ImageVersion:-unknown}"
        printf 'libc\t%s\n' "$(getconf GNU_LIBC_VERSION)"
    } > "$out/environment"
    { dpkg-query -W -f '${Package} ${Version}\n' libc6 libc6-dev linux-libc-dev binutils gcc g++ libstdc++6 \
        libzstd-dev libxml2-dev zlib1g-dev 2> /dev/null || true; } | LC_ALL=C sort > "$out/packages"
}

# The original build graph on both runners, including split, each native part and the relocatable join.
# Its command stream covers the options, paths, tools and start order. The instrumented IR also covers
# the preprocessor inputs (including system headers), flags and the whole-unit optimizer's actual output.
checker_identity()
{
    local tree=$1 revision graph root toolchain ir
    portable
    [[ "${BUSTER_SANITIZER:?}" = address || "$BUSTER_SANITIZER" = memory ]] && [ "${GITHUB_RUN_ATTEMPT:?}" = 1 ] || die "unexpected checker helper configuration"
    git diff --quiet HEAD -- || die "the checker checkout differs from its commit"
    revision=$(git rev-parse HEAD)
    [ "$revision" = "${GITHUB_SHA:?}" ] || die "the checker checkout differs from the candidate"
    graph=$(ninja -C "$tree" -f build-Release.ninja -t commands Release/codegen/main_unit_checker/native.o | sha256sum)
    root=$(toolchain_root)
    toolchain=$(tree_digest "$root")
    ir=$(sha256sum "$tree/CMakeFiles/buster_main_unit_checker.dir/Release/src/buster/compiler/main_unit_checker.c.o")
    printf '%s\n' "${GITHUB_REPOSITORY_ID:?}" "${GITHUB_RUN_ID:?}" "$GITHUB_RUN_ATTEMPT" "$revision" "$BUSTER_SANITIZER" "$toolchain" "${graph%% *}" "${ir%% *}"
    sha256sum < "$tree/build.sh.configuration"
    if [ -f "$tree/start-order/main_unit_checker.txt" ]; then
        sha256sum < "$tree/start-order/main_unit_checker.txt"
    fi
}

# Auto codegen can select whole-unit compilation. Both items then follow the ordinary build path.
checker_prepare()
{
    local role=$1 tree
    ./build.sh configure
    tree=$(dirname "$(dirname "$(./build.sh print-output --config Release)")")
    if ! ninja -C "$tree" -f build-Release.ninja -t query buster_sanitizer_product_inputs > /dev/null 2>&1; then
        summary "the $BUSTER_SANITIZER build uses whole units; the owner builds the complete compiler locally"
    elif [ "$role" = inputs ]; then
        ./build.sh --config Release --target buster_sanitizer_product_inputs --jobs "$(nproc)"
        # Do the once-only oracle builds while item 2 finishes code generation and uploads.
        build_oracles
        printf 'BUSTER_CI_ORACLES_READY=1\n' >> "$GITHUB_ENV"
        printf 'ready=true\ntree=%s\n' "$tree" >> "${GITHUB_OUTPUT:?}"
    else
        checker_build "${RUNNER_TEMP:?}/sanitizer-checker"
    fi
}

# The first four lines identify the protected run. For an ancestor, its authenticated archive
# establishes those coordinates. Every compiler input in the rest of the identity must match.
checker_key()
{
    {
        head -n 1 "$1" &&
            tail -n +5 "$1" &&
            sha256sum < "$RUNNER_TEMP/parent-objects/identity" &&
            git ls-tree HEAD -- tools/ci/hosted-product.sh tools/ci/verified-checker.sh
    } | sha256sum | cut -d ' ' -f1
}

checker_export()
{
    local tree=$1 directory=$2 package=${BUSTER_VERIFIED_CHECKER:?}
    local native="$tree/Release/codegen/main_unit_checker/native.o" key hash ir
    # The helper and the owner must have agreed, including on the runner image and packages.
    cmp -s "$RUNNER_TEMP/expected-checker" "$package/identity" || return 1
    [ -f "$package/parent-environment" ] || return 0
    sha256sum < "$RUNNER_TEMP/parent-objects/identity" | cmp -s - "$package/parent-environment" || return 0
    cmp -s "$native" "$package/native.o" || return 1
    ir=$(sha256sum < "$tree/CMakeFiles/buster_main_unit_checker.dir/Release/src/buster/compiler/main_unit_checker.c.o")
    hash=$(sha256sum < "$native")
    printf '%s  checker.bc\n%s  native.o\n' "${ir%% *}" "${hash%% *}" | cmp -s - "$package/hashes" || return 1
    key=$(checker_key "$package/identity")
    local partial="$RUNNER_TEMP/parent-objects/linked-checker.partial"
    zstd -q -1 -c -- "$native" > "$partial"
    mv -- "$partial" "$directory/checker-$key-${hash%% *}.zst"
}

checker_restore()
{
    local identity=$1 output=$2 entry=${BUSTER_PARENT_CHECKER_ENTRY:?} key hash
    key=$(checker_key "$identity") || return 1
    [[ $entry =~ ^checker-$key-([0-9a-f]{64})\.zst$ ]] || return 1
    hash=${BASH_REMATCH[1]}
    (ulimit -f 524288 && unzip -p "$RUNNER_TEMP/parent-objects/parent.zip" "$entry" | zstd -qdc > "$output") || return 1
    printf '%s  %s\n' "$hash" "$output" | sha256sum --check --status
}

checker_digest()
{
    local package=$1
    {
        cat -- "$package/identity" "$package/hashes"
        if [ -f "$package/parent-environment" ]; then cat -- "$package/parent-environment"; fi
    } | sha256sum
}

checker_build()
{
    local package=$1 tree ir native digest
    tree=$(dirname "$(dirname "$(./build.sh print-output --config Release)")")
    mkdir -p "$package"
    if [ -n "${BUSTER_PARENT_CHECKER_ENTRY:-}" ]; then
        ./build.sh --config Release --target CMakeFiles/buster_main_unit_checker.dir/Release/src/buster/compiler/main_unit_checker.c.o --jobs "$(nproc)"
        checker_identity "$tree" > "$package/identity"
    fi
    if [ -n "${BUSTER_PARENT_CHECKER_ENTRY:-}" ] && checker_restore "$package/identity" "$package/native.o"; then
        summary "reused the passing ancestor's linked native checker after comparing the current instrumented IR and native build graph"
    else
        ./build.sh --config Release --target Release/codegen/main_unit_checker/native.o --jobs "$(nproc)"
        checker_identity "$tree" > "$package/identity"
        cp -- "$tree/Release/codegen/main_unit_checker/native.o" "$package/native.o"
    fi
    ir=$(sha256sum "$tree/CMakeFiles/buster_main_unit_checker.dir/Release/src/buster/compiler/main_unit_checker.c.o")
    native=$(sha256sum "$package/native.o")
    printf '%s  checker.bc\n%s  native.o\n' "${ir%% *}" "${native%% *}" > "$package/hashes"
    if [ -f "$RUNNER_TEMP/parent-objects/identity" ]; then
        sha256sum < "$RUNNER_TEMP/parent-objects/identity" > "$package/parent-environment"
    fi
    digest=$(checker_digest "$package")
    printf 'digest=%s\n' "${digest%% *}" >> "${GITHUB_OUTPUT:?}"
}

checker_select()
{
    local package=$1 expected=$2 tree digest
    digest=$(checker_digest "$package")
    [[ "$expected" =~ ^[0-9a-f]{64}$ ]] && [ "${digest%% *}" = "$expected" ] || die "the checker manifest differs from its artifact name"
    tree=$(dirname "$(dirname "$(./build.sh print-output --config Release)")")
    checker_identity "$tree" > "$RUNNER_TEMP/expected-checker"
    if cmp -s "$RUNNER_TEMP/expected-checker" "$package/identity"; then
        printf 'BUSTER_VERIFIED_CHECKER=%s\n' "$package" >> "${GITHUB_ENV:?}"
        summary "the checker helper matched this runner's instrumented IR, toolchain and native build graph"
    else
        summary "the checker helper differed from this runner's identity; generating native code locally"
    fi
}

build_oracles()
{
    : "${RUNNER_TEMP:?}" "${GITHUB_ENV:?}"
    local oracle="$RUNNER_TEMP/preprocessor-pragma-oracle" server="$RUNNER_TEMP/clang-server" served=0 hosted
    printf 'Building on: %s, %s CPUs\n' "$(sed -n 's/^model name[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo | head -n 1)" "$(nproc)"
    bash tools/build-preprocessor-pragma-oracle.sh "$oracle"
    # The clang server that the semantic driver's checks send the oracle clang's runs to (#2071), linked with the
    # release's static clang and LLVM archives, one copy of LLVM; its build checks one request against a spawned clang.
    # Status 77 is a toolchain without what one copy needs: no server, and the oracle clang runs as children. The
    # hosted installation has what it needs (install-hosted-tools.sh extracts the archives), so there 77 is a regression,
    # a change to the extracted files or the release's layout, which would leave the row green but much slower: it fails.
    hosted=$(hosted_root)
    bash tools/clang-server/build.sh "$server" || served=$?
    if [ "$served" -eq 77 ] && [ -n "$hosted" ]; then
        die "the clang server didn't build with the hosted toolchain ($hosted): status 77, no server, is a regression there (#2071), not a toolchain without one"
    elif [ "$served" -eq 77 ]; then
        echo "::notice::No clang server for this toolchain: the semantic driver's checks run the oracle clang as children."
    elif [ "$served" -ne 0 ]; then
        exit "$served"
    fi
    printf 'BUSTER_PPF_PRAGMA_ORACLE=%s\n' "$oracle" >> "$GITHUB_ENV"
    if [ "$served" -eq 0 ]; then
        printf 'BUSTER_CLANG_SERVER=%s\n' "$server" >> "$GITHUB_ENV"
    fi
}

build_products()
{
    : "${RUNNER_TEMP:?}" "${GITHUB_ENV:?}"
    local compiler oracles='' log="$RUNNER_TEMP/oracles.log" status=0 oracles_status=0
    # The oracles beside the compiler's build rather than before it (#4617): their 10 to 12 s on a hosted runner, one
    # compile and link at a time, were the build step's first seconds on every builder. At the lowest priority they take
    # the CPU the build's jobs leave idle, as at its end, while one part or the link runs alone. Their output follows the
    # build's, and either failure fails the step, theirs first, as when they ran first.
    if [ "${BUSTER_CI_ORACLES_READY:-0}" != 1 ]; then
        (
            renice -n 19 -p "$BASHPID" > /dev/null
            build_oracles
        ) > "$log" 2>&1 &
        oracles=$!
    fi
    # A compile per CPU: build.sh's default, one per physical core, is two on these runners' two cores of two threads,
    # which left the address row's build waiting on CPU (#2030).
    BUSTER_CI_SANITIZER_CHECKER="${BUSTER_VERIFIED_CHECKER:-}" ./build.sh --config Release --jobs "$(nproc)" || status=$?
    if [ -n "$oracles" ]; then
        wait "$oracles" || oracles_status=$?
        cat -- "$log"
        [ "$oracles_status" -eq 0 ] || exit "$oracles_status"
    fi
    [ "$status" -eq 0 ] || exit "$status"
    # The steps after this run the Release configuration's own executable (BUSTER_COMPILER); build/compiler, the
    # compatibility path, is that same file, and the only executable build.sh leaves in build/ itself.
    compiler=$(./build.sh print-output --config Release)
    test -x "$compiler"
    test build/compiler -ef "$compiler"
    test "$(find build -maxdepth 1 -type f -executable | wc -l)" -eq 1
    printf 'BUSTER_COMPILER=%s\n' "$compiler" >> "$GITHUB_ENV"
    clang --version
    llvm-config --version
}

# The inventory's own heading, run by the built executable's runner on the tree it was built in. A shard of a shared
# product has no such tree, so its inventory skips the heading on this record (tools/ci/correctness.tests). The
# producer then checks fixture edits synchronously, before packing or starting suites that read those files.
ownership()
{
    : "${RUNNER_TEMP:?}" "${BUSTER_COMPILER:?}"
    local list="$RUNNER_TEMP/product-ownership.tests" report="$RUNNER_TEMP/product-ownership.report"
    local dependencies="$RUNNER_TEMP/product-runtime-fixtures.report"
    rm -f -- "$RUNNER_TEMP/product-ownership"
    awk -v heading="$ownership_heading" '/^== / { selected = $0 == heading } selected' tools/ci/correctness.tests > "$list"
    [ "$(grep -c '^== ' "$list")" -eq 1 ] || die "the inventory has no heading '$ownership_heading'"
    env -u BUSTER_PRODUCT "$BUSTER_COMPILER" parallel --github --timeout 600 < "$list" 2>&1 | tee "$report"
    # Passed, not skipped: the record's first line is what the shards' inventory reads.
    grep -q ': 1 passed, 0 failed, 0 skipped, 0 not started' "$report" || die "the ownership check didn't pass on the build's tree"
    build/build-regression --runtime-fixtures-only "$BUSTER_COMPILER" 2>&1 | tee "$dependencies"
    {
        printf 'passed\n'
        printf '%s\n' "${ownership_heading#== }"
        grep -m 1 ': 1 passed, 0 failed, 0 skipped, 0 not started' "$report"
        cat -- "$dependencies"
    } > "$RUNNER_TEMP/product-ownership"
}

pack()
{
    local output=$1 staging product start=$SECONDS digest bytes unpacked
    : "${RUNNER_TEMP:?}" "${GITHUB_OUTPUT:?}"
    portable
    test -f "$RUNNER_TEMP/product-ownership" || die "the ownership check hasn't passed on this build's tree"
    mkdir -p -- "$output"
    output=$(cd -- "$output" && pwd)
    test ! -e "$output/product.tar.zst" || die "$output already holds a product"
    staging=$(mktemp -d "$output/staging.XXXXXXXX")
    product="$staging/product"
    mkdir -p "$product/bin"
    cp -- "${BUSTER_COMPILER:?}" "$product/bin/compiler"
    cp -- "${BUSTER_PPF_PRAGMA_ORACLE:?}" "$product/bin/preprocessor-pragma-oracle"
    [ -n "${BUSTER_CLANG_SERVER:-}" ] || die "no clang server to pack: the hosted toolchain's build gives one (#2071)"
    cp -- "$BUSTER_CLANG_SERVER" "$product/bin/clang-server"
    chmod 0755 "$product"/bin/*
    cp -- build/compile_commands.json "$product/compile_commands.json"
    identity "$product" "$product/identity"
    provenance "$product/provenance"
    cp -- "$RUNNER_TEMP/product-ownership" "$product/provenance/ownership"
    test ! -e "$output/record" || die "$output already holds a product's record"
    mkdir -p "$output/record"
    cp -R -- "$product/identity" "$product/provenance" "$output/record/"
    (cd "$product" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum) > "$staging/files.sha256"
    mv -- "$staging/files.sha256" "$product/files.sha256"
    unpacked=$(du -sb "$product" | cut -f 1)
    for file in "$product"/bin/*; do
        summary "${file##*/}: $(stat -c %s "$file") bytes"
    done
    # Fixed names, owners, times and order: the same build packs to the same bytes.
    tar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 --format=gnu -C "$staging" -cf - product |
        zstd -q -T0 -3 -o "$output/product.tar.zst"
    rm -rf -- "$staging"
    digest=$(sha256sum < "$output/product.tar.zst" | cut -c 1-64)
    bytes=$(stat -c %s "$output/product.tar.zst")
    printf 'digest=%s\nbytes=%s\n' "$digest" "$bytes" >> "$GITHUB_OUTPUT"
    printf 'BUSTER_PRODUCT=%s\n' "$output/record" >> "${GITHUB_ENV:?}"
    summary "packed product.tar.zst: $bytes bytes ($unpacked unpacked), SHA-256 $digest, in $((SECONDS - start)) s"
}

install_product()
{
    local download=$1 digest=$2 archive staging product actual start=$SECONDS file listing names
    : "${RUNNER_TEMP:?}" "${GITHUB_ENV:?}"
    portable
    [[ "$digest" =~ ^[0-9a-f]{64}$ ]] || die "the producer gave no SHA-256 for this row's product: '$digest'"
    # The artifact is the archive alone.
    [ "$(find "$download" -mindepth 1 | wc -l)" -eq 1 ] && [ -f "$download/product.tar.zst" ] ||
        die "the downloaded artifact isn't product.tar.zst alone: $(find "$download" -mindepth 1 | head -n 5 | tr '\n' ' ')"
    archive="$download/product.tar.zst"
    actual=$(sha256sum < "$archive" | cut -c 1-64)
    [ "$actual" = "$digest" ] || die "the downloaded product's SHA-256 is $actual, its producer's $digest"
    # Only directories and regular files, all under product/, before anything is extracted.
    listing=$(tar --zstd -tvf "$archive") || die "the product isn't a readable archive"
    if grep -Ev '^[-d]' <<< "$listing" | grep -q .; then
        die "the product holds entries that are neither files nor directories"
    fi
    names=$(tar --zstd -tf "$archive") || die "the product isn't a readable archive"
    if grep -Ev '^product(/|$)' <<< "$names" | grep -q . || grep -Eq '(^|/)\.\.(/|$)' <<< "$names"; then
        die "the product holds paths outside product/"
    fi
    staging=$(mktemp -d "$RUNNER_TEMP/compiler-product.XXXXXXXX")
    tar --zstd -xf "$archive" -C "$staging" --no-same-owner
    product="$staging/product"
    test -f "$product/files.sha256" || die "the product has no list of its files"
    # Exactly the listed files, each with its hash: a partial or altered extraction fails here.
    if ! (cd "$product" && find . -type f ! -path ./files.sha256 -print0 | LC_ALL=C sort -z | tr '\0' '\n') |
        cmp -s - <(sed -E 's/^[0-9a-f]{64}  //' "$product/files.sha256"); then
        die "the product's files aren't the ones it lists"
    fi
    (cd "$product" && sha256sum --check --strict --quiet files.sha256) || die "a product file's SHA-256 differs from its list"
    # The server too: a product is built with the hosted toolchain, where `build` fails without one.
    test -x "$product/bin/compiler" && test -x "$product/bin/preprocessor-pragma-oracle" && test -x "$product/bin/clang-server" ||
        die "the product lacks its executables"
    # The same identity, computed here from this checkout, these settings, this toolchain and this runner.
    identity "$product" "$staging/expected"
    if ! diff -r "$product/identity" "$staging/expected" > "$staging/difference"; then
        cat "$staging/difference"
        die "this row's product was built for another configuration than this shard's (the difference is above)"
    fi
    provenance "$staging/here"
    for file in environment packages; do
        if ! diff "$product/provenance/$file" "$staging/here/$file" > "$staging/provenance-$file"; then
            printf '::notice title=Shared compiler product::the producer'"'"'s runner differs from this one (%s; reported, not compared):\n' "$file"
            cat "$staging/provenance-$file"
        fi
    done
    # Each executable runs here before the suite does.
    "$product/bin/compiler" --version > /dev/null || die "the product's compiler doesn't run on this runner"
    "$product/bin/preprocessor-pragma-oracle" --version > /dev/null || die "the product's pragma oracle doesn't run on this runner"
    [ "$("$product/bin/clang-server" --version)" = "$(clang -dumpversion)" ] || die "the product's clang server doesn't run as this clang"
    # Where `build` puts them. The compiler finds its headers from its own path (build/ in the checkout), so it goes in
    # build/ itself; build.sh's tree is left to the commands that build in it.
    mkdir -p build
    test ! -e build/compiler || die "build/compiler already exists"
    mv -- "$product/bin/compiler" build/compiler
    mv -- "$product/compile_commands.json" build/compile_commands.json
    mv -- "$product/bin/preprocessor-pragma-oracle" "$RUNNER_TEMP/preprocessor-pragma-oracle"
    test "$(find build -maxdepth 1 -type f -executable | wc -l)" -eq 1
    {
        printf 'BUSTER_COMPILER=%s\n' "$PWD/build/compiler"
        printf 'BUSTER_PPF_PRAGMA_ORACLE=%s\n' "$RUNNER_TEMP/preprocessor-pragma-oracle"
        mv -- "$product/bin/clang-server" "$RUNNER_TEMP/clang-server"
        printf 'BUSTER_CLANG_SERVER=%s\n' "$RUNNER_TEMP/clang-server"
        # The product's identity and provenance, which the inventory's ownership heading reads.
        printf 'BUSTER_PRODUCT=%s\n' "$product"
    } >> "$GITHUB_ENV"
    sed -n 's/^cpu\t/producer cpu: /p' "$product/provenance/host"
    summary "verified and installed product.tar.zst ($(stat -c %s "$archive") bytes, SHA-256 $digest) in $((SECONDS - start)) s"
}

case "${1:-}" in
    toolchain-digest) tree_digest "$(toolchain_root)" ;;
    checker-build) checker_prepare helper ;;
    checker-inputs) checker_prepare inputs ;;
    checker-export) checker_export "${2:?build tree}" "${3:?publish directory}" ;;
    checker-select) checker_select "${2:?checker package directory}" "${3:?checker artifact digest}" ;;
    build)
        [ $# -eq 1 ] || { echo 'usage: hosted-product.sh build' >&2; exit 2; }
        build_products
        ;;
    ownership)
        [ $# -eq 1 ] || { echo 'usage: hosted-product.sh ownership' >&2; exit 2; }
        ownership
        ;;
    pack)
        [ $# -eq 2 ] || { echo 'usage: hosted-product.sh pack DIRECTORY' >&2; exit 2; }
        pack "$2"
        ;;
    install)
        [ $# -eq 3 ] || { echo 'usage: hosted-product.sh install DIRECTORY DIGEST' >&2; exit 2; }
        install_product "$2" "$3"
        ;;
    *)
        echo 'usage: hosted-product.sh build | ownership | pack DIRECTORY | install DIRECTORY DIGEST' >&2
        exit 2
        ;;
esac
