#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# On a merge group's vector row, its plain configuration's builder (n1) and its sanitizer configurations', ccache
# preprocesses with the current compiler. Its only remote store is a read-only directory from a passing first-parent
# ancestor's queue run. Every run starts an empty local store. A pull request's plain builder reads the same archives
# from its base's ancestry, and publishes none (#4617).
set -euo pipefail
shopt -s inherit_errexit
root=${RUNNER_TEMP:?}/parent-objects
launcher=$root/bin/ccache

release=ccache-4.14.4-linux-x86_64-glibc
release_sha=239cfd2344a3de92629c7a517fea55f6d81f72bfcfae16075e6415628a57202a
max_parents=8
download_timeout=${BUSTER_PARENT_DOWNLOAD_TIMEOUT:-90s}
download_attempts=${BUSTER_PARENT_DOWNLOAD_ATTEMPTS:-2}
download_backoff=${BUSTER_PARENT_DOWNLOAD_BACKOFF:-5s}

# A depth-one checkout still has the full commit object. Its first parent follows the tree header.
first_parent()
{
    sed -n '2s/^parent //p'
}

prepare()
{
    local directory=$1
    mkdir -p -- "$directory"
    if timeout 15s bash tools/ci/cached-download.sh "https://github.com/ccache/ccache/releases/download/v4.14.4/$release.tar.gz" \
        "$release_sha" "$directory/ccache.partial"; then
        mv -- "$directory/ccache.partial" "$directory/ccache.tar.gz"
        [ "${GITHUB_RUN_ATTEMPT:?}" != 1 ] || discover "$directory"
    else
        rm -f -- "$directory/ccache.partial"
        echo 'The optional object-cache tool is unavailable. Products will use the normal compiler.'
    fi
}

# Query exact SHAs, nearest first, until one has passed. Only its row archives are looked up: the four configurations'
# on a merge group, the plain one's on a pull request, whose row has no other.
# The shallow consumers can reproduce every link using the intervening raw Git commit objects in their handoff.
discover()
{
    local directory=$1 parent run attempt name id digest runs fields artifact row depth proof
    local api="repos/${GITHUB_REPOSITORY:?}/actions"
    local -a rows=(none address memory thread)
    if [ "${GITHUB_EVENT_NAME:?}" = pull_request ]; then
        rows=(none)
    fi
    parent=$(git cat-file commit HEAD | first_parent) || return 1
    [ "$(git rev-parse HEAD)" = "${GITHUB_SHA:?}" ] || return 1
    for ((depth = 1; depth <= max_parents; depth++)); do
        [[ $parent =~ ^[0-9a-f]{40}$ ]] || return 0
        runs=$(timeout 5s gh api "$api/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=$parent&per_page=5") || return 0
        if fields=$(jq -er --arg sha "$parent" --arg repo "${GITHUB_REPOSITORY_ID:?}" --arg current "${GITHUB_RUN_ID:?}" '
            first(.workflow_runs[] | select(.status=="completed" and .conclusion=="success" and .event=="merge_group"
              and .path==".github/workflows/9700x.yml" and .head_sha==$sha and (.head_branch|startswith("gh-readonly-queue/main/"))
              and (.repository.id|tostring)==$repo and (.head_repository.id|tostring)==$repo and (.id|tostring)!=$current)
              | [.id,.run_attempt] | @tsv)' <<< "$runs"); then
            break
        fi
        ((depth < max_parents)) || return 0
        proof="$directory/$parent.commit"
        git cat-file commit "$parent" > "$proof" 2>/dev/null || return 0
        parent=$(first_parent < "$proof")
    done
    read -r run attempt <<< "$fields"
    [[ $run =~ ^[0-9]+$ && $attempt =~ ^[0-9]+$ ]] || return 0
    mkdir -p -- "$directory"
    for row in "${rows[@]}"; do
        name="compiler-objects-vector-$row-O3-$attempt"
        artifact=$(timeout 5s gh api "$api/runs/$run/artifacts?name=$name&per_page=2") || continue
        fields=$(jq -er --arg name "$name" --arg sha "$parent" --arg run "$run" '
            [.artifacts[] | select(.expired==false and .name==$name and (.workflow_run.id|tostring)==$run
              and .workflow_run.head_sha==$sha and .size_in_bytes>0 and .size_in_bytes<=536870912)] | select(length==1)
              | .[0] | [.id,.digest] | @tsv' <<< "$artifact") || continue
        read -r id digest <<< "$fields"
        [[ $id =~ ^[0-9]+$ && $digest =~ ^sha256:[0-9a-f]{64}$ ]] || continue
        printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$GITHUB_REPOSITORY_ID" "$parent" "$run" "$attempt" "$row" "$id" "$digest" > "$directory/$row"
    done
}

# Start with the first parent named in the consumer's checkout. Each intermediate object must hash to the
# commit just named. A second parent, a disconnected commit or a ninth hop cannot reach the receipt.
ancestor_distance()
{
    local current=$1 source=$2 directory=$3 depth proof
    for ((depth = 1; depth <= max_parents; depth++)); do
        [[ $current =~ ^[0-9a-f]{40}$ ]] || return 1
        if [ "$current" = "$source" ]; then
            printf '%d\n' "$depth"
            return 0
        fi
        ((depth < max_parents)) || return 1
        proof="$directory/$current.commit"
        [ -f "$proof" ] && [ ! -L "$proof" ] && [ "$(git hash-object -t commit --stdin < "$proof")" = "$current" ] || return 1
        current=$(first_parent < "$proof")
    done
    return 1
}

restore_parent()
{
    local parent=$1 repo sha run attempt row id digest extra entry key depth checker=
    local try status bytes reason verified=0
    local receipt="${BUSTER_HOSTED_OFFLINE:?}/parent-objects/$BUSTER_SANITIZER"
    local api="repos/${GITHUB_REPOSITORY:?}/actions"
    [ -f "$receipt" ] && [ "${BUSTER_SANITIZER_OPTIMIZATION:?}" = 3 ] || return 1
    read -r repo sha run attempt row id digest extra < "$receipt" || return 1
    [[ -z $extra && $repo = "$GITHUB_REPOSITORY_ID" && $sha =~ ^[0-9a-f]{40}$ && $row = "$BUSTER_SANITIZER" &&
       $run =~ ^[0-9]+$ && $run != "${GITHUB_RUN_ID:?}" && $attempt =~ ^[0-9]+$ && $id =~ ^[0-9]+$ && $digest =~ ^sha256:[0-9a-f]{64}$ ]] || return 1
    depth=$(ancestor_distance "$parent" "$sha" "${receipt%/*}") || return 1
    for ((try = 1; try <= download_attempts; try++)); do
        rm -f -- "$root/parent.zip" "$root/download.err"
        status=0
        timeout "$download_timeout" gh api "$api/artifacts/$id/zip" > "$root/parent.zip" 2> "$root/download.err" || status=$?
        if [ "$status" -eq 0 ] && printf '%s  %s\n' "${digest#sha256:}" "$root/parent.zip" | sha256sum --check --status; then
            verified=1
            break
        fi
        bytes=0
        if [ -f "$root/parent.zip" ]; then
            bytes=$(wc -c < "$root/parent.zip" | tr -d '[:space:]')
        fi
        reason=''
        if [ -s "$root/download.err" ]; then
            IFS= read -r reason < "$root/download.err" || true
        fi
        if [ "$status" -eq 124 ]; then
            printf 'Parent object archive %s download attempt %d/%d timed out after %s (%s bytes%s).\n' \
                "$id" "$try" "$download_attempts" "$download_timeout" "$bytes" "${reason:+: $reason}"
        elif [ "$status" -ne 0 ]; then
            printf 'Parent object archive %s download attempt %d/%d failed (exit %d, %s bytes%s).\n' \
                "$id" "$try" "$download_attempts" "$status" "$bytes" "${reason:+: $reason}"
        else
            printf 'Parent object archive %s download attempt %d/%d failed SHA-256 verification (%s bytes).\n' \
                "$id" "$try" "$download_attempts" "$bytes"
        fi
        rm -f -- "$root/parent.zip" "$root/download.err"
        if ((try < download_attempts)) && [ "$download_backoff" != 0 ] && [ "$download_backoff" != 0s ]; then
            sleep "$download_backoff"
        fi
    done
    rm -f -- "$root/download.err"
    [ "$verified" -eq 1 ] || return 1
    # The publisher exports regular, self-contained result records. No cache configuration, manifests or inode cache.
    unzip -Z1 "$root/parent.zip" > "$root/entries" || return 1
    [ -s "$root/entries" ] || return 1
    while IFS= read -r entry; do
        if [[ $entry =~ ^checker-[0-9a-f]{64}-[0-9a-f]{64}\.zst$ ]]; then
            [[ -z $checker && ($row = address || $row = memory) ]] || return 1
            checker=$entry
            continue
        fi
        [[ $entry =~ ^([0-9a-f]/){2,4}[0-9a-f]+$ ]] || return 1
        key=${entry//\//}
        [ "${#key}" = 40 ] && [ ! -e "$root/restored/$entry" ] || return 1
        mkdir -p -- "$root/restored/${entry%/*}" || return 1
        unzip -p "$root/parent.zip" "$entry" > "$root/restored/$entry" || return 1
    done < "$root/entries"
    if [[ -n $checker && (${BUSTER_VECTOR_ITEM:?} = a2 || $BUSTER_VECTOR_ITEM = m2) ]]; then
        printf 'BUSTER_PARENT_CHECKER_ENTRY=%s\n' "$checker" >> "$GITHUB_ENV"
    fi
    printf 'CCACHE_REMOTE_STORAGE=file:%s @layout=local\n' "$root/restored" >> "$GITHUB_ENV"
    printf 'Using compiler objects from first-parent ancestor %s at distance %s, passing run %s attempt %s, archive %s\n' "$sha" "$depth" "$run" "$attempt" "$digest"
}

setup()
{
    # A merge group's vector configurations, and a pull request's, whose vector row is the plain one alone.
    case "${GITHUB_EVENT_NAME:?}:${BUSTER_HOST_ARCH:?}:${BUSTER_SANITIZER:?}" in
        merge_group:vector:none|merge_group:vector:address|merge_group:vector:memory|merge_group:vector:thread|pull_request:vector:none) ;;
        *) exit 2 ;;
    esac
    mkdir "$root"
    # Every consumer reproduces its owner's CMake configuration when verifying the row product.
    printf 'BUSTER_QUEUE_OBJECT_LAUNCHER=%s/tools/ci/parent-objects.sh\n' "$PWD" >> "$GITHUB_ENV"
    case "${BUSTER_VECTOR_ITEM:?}:${GITHUB_RUN_ATTEMPT:?}" in
        a1:1|a2:1|m1:1|m2:1|t1:1|n1:1) ;;
        *) return ;;
    esac
    local archive="${BUSTER_HOSTED_OFFLINE:?}/parent-objects/ccache.tar.gz"
    if [ ! -f "$archive" ] || ! printf '%s  %s\n' "$release_sha" "$archive" | sha256sum --check --status; then
        echo 'Using the normal compiler without the optional verified object-cache tool.'
        return
    fi
    mkdir "$root/bin"
    tar -xzf "$archive" -C "$root/bin" --strip-components=1 --no-same-owner "$release/ccache" "$release/LICENSE.md"
    printf 'BUSTER_PARENT_OBJECT_CACHE=%s\n' "$launcher" >> "$GITHUB_ENV"
    test "$(git rev-parse HEAD)" = "${GITHUB_SHA:?}"
    git diff --quiet HEAD --
    # ccache covers the preprocessed source and its effective compiler options (or the input bitcode for -x ir).
    # Also bind the result to the complete hosted toolchain, runner packages and this build's CMake/codegen rules.
    {
        printf 'format 1\nrow %s O%s\nimage %s %s\n' "$BUSTER_SANITIZER" "${BUSTER_SANITIZER_OPTIMIZATION:?}" "${ImageOS:?}" "${ImageVersion:?}"
        bash tools/ci/hosted-product.sh toolchain-digest
        git ls-tree -r HEAD -- build.sh CMakeLists.txt cmake tools/codegen tools/ci/hosted-tools.lock tools/ci/parent-objects.sh
        dpkg-query -W -f='${binary:Package} ${Version}\n' | LC_ALL=C sort
    } > "$root/identity"
    mkdir "$root/local"
    : > "$root/ccache.conf"
    {
        printf 'CCACHE_CONFIGPATH=%s/ccache.conf\nCCACHE_DIR=%s/local\nCCACHE_EXTRAFILES=%s/identity\n' "$root" "$root" "$root"
        printf 'CCACHE_NODIRECT=1\nCCACHE_COMPILERCHECK=content\nCCACHE_NOHARDLINK=1\nCCACHE_NOFILECLONE=1\n'
    } >> "$GITHUB_ENV"
    local parent
    parent=$(git cat-file commit HEAD | first_parent)
    if ! restore_parent "$parent"; then
        printf 'No verified first-parent objects for %s. Compiling locally.\n' "$parent"
    fi
}

publish()
{
    local tree record relative digest seen=0 count=0 extracted="$root/extracted"
    # Only a passing merge group's records reach a later candidate or pull request (discover); a pull request reads them.
    [ "${GITHUB_EVENT_NAME:?}" = merge_group ] || exit 2
    local -A used=()
    local -a directories
    tree=$(dirname "$(dirname "$(./build.sh print-output --config Release)")")
    directories=("$tree/CMakeFiles")
    if [ -d "$tree/Release/codegen" ]; then directories+=("$tree/Release/codegen"); fi
    # Only export records for bytes the current product built or restored. Unused parent records stay in restored/.
    # The normal CMake objects include optimized bitcode for the partitioned units. Part objects are linked by Ninja.
    while IFS= read -r -d '' record; do
        digest=$(sha256sum < "$record")
        used[${digest%% *}]=1
    done < <(find "${directories[@]}" -type f \
        \( -path '*/CMakeFiles/buster_*.dir/Release/src/buster/compiler/*.c.o' -o -path '*/Release/codegen/main_unit_*/part*.o' \) -print0)
    mkdir "$extracted" "$root/publish"
    while IFS= read -r -d '' record; do
        relative=${record#"$root/local/"}
        [[ $relative =~ ^([0-9a-f]/){2,4}[0-9a-f]+$ ]] || continue
        seen=$((seen + 1))
        rm -f -- "$extracted/ccache-result.o"
        (cd "$extracted" && "$launcher" --extract-result "$record")
        digest=$(sha256sum < "$extracted/ccache-result.o")
        if [ -n "${used[${digest%% *}]:-}" ]; then
            install -D -m 644 -- "$record" "$root/publish/$relative"
            count=$((count + 1))
        fi
    done < <(find "$root/local" -type f -print0)
    if [ -n "${BUSTER_VERIFIED_CHECKER:-}" ]; then
        if ! bash tools/ci/hosted-product.sh checker-export "$tree" "$root/publish"; then
            echo "Could not publish the linked checker. Keeping the verified compiler object records."
        fi
    fi
    "$launcher" --show-stats
    printf 'Confirmed %d of %d cache records against the product objects.\n' "$count" "$seen"
    [ "$count" -eq 0 ] || echo 'objects=true' >> "$GITHUB_OUTPUT"
}

case "${1:-}" in
    /*)
        # Ninja passes the real Clang path first. A runner without a verified store executes it directly.
        if [ -n "${BUSTER_PARENT_OBJECT_CACHE:-}" ]; then exec "$BUSTER_PARENT_OBJECT_CACHE" "$@"; fi
        exec "$@"
        ;;
    prepare) prepare "${2:?run-specific input directory}" ;;
    setup) setup ;;
    publish) publish ;;
    *) echo 'usage: parent-objects.sh prepare DIRECTORY | setup | publish' >&2; exit 2 ;;
esac
