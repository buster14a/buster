#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
# Exercise the queue provenance checks without credentials, network or an installed toolchain.
set -euo pipefail
script=$PWD/tools/ci/parent-objects.sh
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
mkdir -p repo/tools/ci bin records/a/b
git -C repo init -q
git -C repo config user.name fixture
git -C repo config user.email fixture@example.invalid
for generation in {1..8}; do git -C repo commit --allow-empty -qm "generation $generation"; done
tree=$(git -C repo rev-parse 'HEAD^{tree}')
side=$(git -C repo commit-tree "$tree" -p HEAD -m side)
merge=$(git -C repo commit-tree "$tree" -p HEAD -p "$side" -m merge)
git -C repo update-ref HEAD "$merge"
parent=$(git -C repo rev-parse HEAD)
printf 'parent fixture\n' > repo/input
git -C repo add input
git -C repo -c user.name=fixture -c user.email=fixture@example.invalid commit -qm candidate
mv repo history
git clone -q --depth 1 "file://$work/history" repo
git clone -q --depth 9 "file://$work/history" preparation
eighth=$(git -C history rev-parse HEAD~8)
ninth=$(git -C history rev-parse HEAD~9)
test "$(git -C repo rev-parse --is-shallow-repository)" = true
mkdir -p repo/tools/ci
release=ccache-4.14.4-linux-x86_64-glibc
mkdir "$release"
printf '#!/bin/sh\nexec "$@"\n' > "$release/ccache"
chmod +x "$release/ccache"
touch "$release/LICENSE.md"
tar -czf tool.tar.gz "$release"
tool_digest=$(sha256sum < tool.tar.gz)
sed "s/^release_sha=.*/release_sha=${tool_digest%% *}/" "$script" > repo/tools/ci/parent-objects.sh
chmod +x repo/tools/ci/parent-objects.sh
script="$work/repo/tools/ci/parent-objects.sh"
printf '#!/bin/sh\ncp "$FIXTURE/tool.tar.gz" "$3"\n' > repo/tools/ci/cached-download.sh
mkdir -p preparation/tools/ci
cp repo/tools/ci/cached-download.sh preparation/tools/ci/
printf '#!/bin/sh\necho fixture-toolchain\n' > repo/tools/ci/hosted-product.sh
printf 'record\n' > records/a/b/12345678901234567890123456789012345678
(cd records && zip -q "$work/archive.zip" a/b/12345678901234567890123456789012345678)
digest=$(sha256sum < archive.zip)
export PATH="$work/bin:$PATH" FIXTURE="$work" GITHUB_REPOSITORY=owner/project GITHUB_REPOSITORY_ID=42
export GITHUB_SHA="$(git -C repo rev-parse HEAD)" GITHUB_EVENT_NAME=merge_group GITHUB_RUN_ATTEMPT=1
export GITHUB_RUN_ID=51
export BUSTER_VECTOR_ITEM=a1 BUSTER_SANITIZER=address BUSTER_SANITIZER_OPTIMIZATION=3 BUSTER_HOST_ARCH=vector
export ImageOS=ubuntu26 ImageVersion=fixture
export BUSTER_PARENT_DOWNLOAD_BACKOFF=0
cat > bin/gh <<'GH'
#!/usr/bin/env bash
set -eu
[ "$1" = api ]
printf '%s\n' "$2" >> "$FIXTURE/gh-requests"
case "$2" in
    "repos/owner/project/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=$PARENT&per_page=5") cat "$FIXTURE/run.json" ;;
    "repos/owner/project/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=${OTHER_PARENT:-absent}&per_page=5") cat "$FIXTURE/other.json" ;;
    "repos/owner/project/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha="*"&per_page=5") echo '{"workflow_runs":[]}' ;;
    'repos/owner/project/actions/runs/50/artifacts?name=compiler-objects-vector-address-O3-1&per_page=2') cat "$FIXTURE/artifact.json" ;;
    'repos/owner/project/actions/runs/50/artifacts?name=compiler-objects-vector-none-O3-1&per_page=2') jq '.artifacts[0].name="compiler-objects-vector-none-O3-1"' "$FIXTURE/artifact.json" ;;
    repos/owner/project/actions/artifacts/60/zip)
        if [ -f "$FIXTURE/fail_downloads" ]; then
            rem=$(cat "$FIXTURE/fail_downloads")
            if [ "${rem:-0}" -gt 0 ]; then
                printf '%d\n' "$((rem - 1))" > "$FIXTURE/fail_downloads"
                echo 'simulated artifact download failure' >&2
                exit "${FIXTURE_DOWNLOAD_EXIT:-1}"
            fi
        fi
        cat "$FIXTURE/archive.zip" ;;
    *) exit 1 ;;
esac
GH
chmod +x bin/gh
export PARENT="$parent"
jq -n --arg sha "$parent" '{workflow_runs:[{id:50,run_attempt:1,event:"merge_group",status:"completed",conclusion:"success",
    path:".github/workflows/9700x.yml",head_branch:"gh-readonly-queue/main/pr-1-fixture",head_sha:$sha,repository:{id:42},head_repository:{id:42}}]}' > run.good
jq -n --arg sha "$parent" --arg digest "sha256:${digest%% *}" '{artifacts:[{id:60,expired:false,name:"compiler-objects-vector-address-O3-1",
    size_in_bytes:1000,workflow_run:{id:50,head_sha:$sha},digest:$digest}]}' > artifact.good
check()
{
    local path=$1 accepted=$2
    export RUNNER_TEMP="$work/$path" GITHUB_ENV="$work/$path/env"
    mkdir "$RUNNER_TEMP"
    export BUSTER_HOSTED_OFFLINE="$RUNNER_TEMP/offline"
    local directory="$BUSTER_HOSTED_OFFLINE/parent-objects"
    : > "$work/gh-requests"
    (cd preparation && bash "$script" prepare "$directory") > "$RUNNER_TEMP/log" 2>&1
    cp "$work/gh-requests" "$RUNNER_TEMP/gh-requests"
    case "$path" in
        changed-proof) echo changed >> "$directory/$parent.commit" ;;
        missing-proof) rm "$directory/$parent.commit" ;;
        second-parent-receipt) sed -i "s/$eighth/$side/g" "$directory/$BUSTER_SANITIZER" ;;
        ninth-parent-receipt)
            git -C history cat-file commit "$eighth" > "$directory/$eighth.commit"
            sed -i "s/$eighth/$ninth/g" "$directory/$BUSTER_SANITIZER" ;;
        same-run-receipt) sed -i "s/\b50\b/$GITHUB_RUN_ID/" "$directory/$BUSTER_SANITIZER" ;;
    esac
    (cd repo && bash "$script" setup) >> "$RUNNER_TEMP/log" 2>&1
    if [ "$accepted" = yes ]; then
        grep -Fxq "CCACHE_REMOTE_STORAGE=file:$RUNNER_TEMP/parent-objects/restored @layout=local" "$GITHUB_ENV"
        cmp records/a/b/12345678901234567890123456789012345678 "$RUNNER_TEMP/parent-objects/restored/a/b/12345678901234567890123456789012345678"
    else
        if grep -q '^CCACHE_REMOTE_STORAGE=' "$GITHUB_ENV"; then echo "accepted $path" >&2; exit 1; fi
    fi
}
cp run.good run.json
cp artifact.good artifact.json
check success yes
grep -q 'distance 1,' "$RUNNER_TEMP/log"
export OTHER_PARENT="$eighth"
jq --arg sha "$eighth" '.workflow_runs[0].head_sha=$sha' run.good > other.json
check prefer-nearest yes
grep -q 'distance 1,' "$RUNNER_TEMP/log"
check same-run-receipt no
export PARENT="$eighth"
export OTHER_PARENT="$parent"
jq '.workflow_runs[0].status="in_progress" | .workflow_runs[0].conclusion=null' run.good > other.json
jq --arg sha "$eighth" '.workflow_runs[0].head_sha=$sha' run.good > run.json
jq --arg sha "$eighth" '.artifacts[0].workflow_run.head_sha=$sha' artifact.good > artifact.json
check eighth-parent yes
grep -q 'distance 8,' "$RUNNER_TEMP/log"
check changed-proof no
check missing-proof no
check second-parent-receipt no
check ninth-parent-receipt no
unset OTHER_PARENT
for unreachable in "$side" "$ninth"; do
    export PARENT="$unreachable"
    jq --arg sha "$unreachable" '.workflow_runs[0].head_sha=$sha' run.good > run.json
    jq --arg sha "$unreachable" '.artifacts[0].workflow_run.head_sha=$sha' artifact.good > artifact.json
    check "unreachable-$unreachable" no
done
export PARENT="$parent"
cp artifact.good artifact.json
test_number=0
for mutation in '.conclusion="failure"' '.status="in_progress"' '.event="pull_request"' '.head_branch="main"' '.head_sha="sibling"' \
    '.repository.id=43' '.head_repository.id=43' '.path=".github/workflows/other.yml"' '.id=51' '.run_attempt=2'; do
    jq ".workflow_runs[] |= ($mutation)" run.good > run.json
    check "run-$((test_number+=1))" no
done
cp run.good run.json
for mutation in '.expired=true' '.name="compiler-objects-vector-thread-O3-1"' '.workflow_run.id=51' '.workflow_run.head_sha="old"' \
    '.digest="sha256:bad"' '.size_in_bytes=536870913'; do
    jq ".artifacts[] |= ($mutation)" artifact.good > artifact.json
    check "artifact-$((test_number+=1))" no
done
cp artifact.good artifact.json
printf 'altered' >> archive.zip
check changed-archive no
grep -q 'failed SHA-256 verification' "$RUNNER_TEMP/log"
rm archive.zip
printf 'unexpected entry' > unexpected
zip -q archive.zip unexpected
digest=$(sha256sum < archive.zip)
jq --arg digest "sha256:${digest%% *}" '.artifacts[0].digest=$digest' artifact.good > artifact.json
check unknown-archive-member no
# The optional linked checker is available only to an address/memory helper after verification
# of the entire archive and its ordinary object records. Ambiguous names invalidate the archive.
rm archive.zip
checker="checker-$(printf '%064d' 1)-$(printf '%064d' 2).zst"
(cd records && zip -q "$work/archive.zip" a/b/*)
touch "$checker"
zip -q archive.zip "$checker"
refresh_digest()
{
    digest=$(sha256sum < archive.zip)
    jq --arg digest "sha256:${digest%% *}" '.artifacts[0].digest=$digest' artifact.good > artifact.json
}
refresh_digest
BUSTER_VECTOR_ITEM=a2 check helper-checker yes
grep -Fxq "BUSTER_PARENT_CHECKER_ENTRY=$checker" "$GITHUB_ENV"
check owner-checker yes
if grep -q '^BUSTER_PARENT_CHECKER_ENTRY=' "$GITHUB_ENV"; then exit 1; fi
# Verify transient download failure recovery and persistent timeout diagnostics.
printf '1\n' > "$FIXTURE/fail_downloads"
check retry-transient-failure yes
grep -q 'download attempt 1/2 failed (exit 1' "$RUNNER_TEMP/log"
grep -q 'simulated artifact download failure' "$RUNNER_TEMP/log"
printf '2\n' > "$FIXTURE/fail_downloads"
FIXTURE_DOWNLOAD_EXIT=124 check retry-timeout no
grep -q 'timed out after' "$RUNNER_TEMP/log"
rm -f "$FIXTURE/fail_downloads"
second="checker-$(printf '%064d' 3)-$(printf '%064d' 4).zst"
touch "$second"
zip -q archive.zip "$second"
refresh_digest
check multiple-checkers no
# The plain configuration's builder (#4617): a merge group's restores and publishes as the sanitizer builders do, and
# a pull request's restores, read-only, from the same passing queue archives, having asked for the plain row's alone.
rm archive.zip
(cd records && zip -q "$work/archive.zip" a/b/*)
refresh_digest
BUSTER_SANITIZER=none BUSTER_VECTOR_ITEM=n1 check queue-plain yes
grep -q 'artifacts?name=compiler-objects-vector-none-O3-1&' "$RUNNER_TEMP/gh-requests"
grep -q 'artifacts?name=compiler-objects-vector-thread-O3-1&' "$RUNNER_TEMP/gh-requests"
BUSTER_SANITIZER=none BUSTER_VECTOR_ITEM=n2 check queue-plain-consumer no
grep -Fxq "BUSTER_QUEUE_OBJECT_LAUNCHER=$work/repo/tools/ci/parent-objects.sh" "$GITHUB_ENV"
GITHUB_EVENT_NAME=pull_request BUSTER_SANITIZER=none BUSTER_VECTOR_ITEM=n1 check pull-request-plain yes
grep -q 'artifacts?name=compiler-objects-vector-none-O3-1&' "$RUNNER_TEMP/gh-requests"
if grep -q 'artifacts?name=compiler-objects-vector-\(address\|memory\|thread\)-' "$RUNNER_TEMP/gh-requests"; then
    echo 'a pull request looked up a sanitizer configuration'"'"'s archive' >&2
    exit 1
fi
# A pull request's other configurations have no row to read for, and it publishes nothing.
mkdir "$work/pull-request-sanitizer"
if (cd repo && GITHUB_EVENT_NAME=pull_request RUNNER_TEMP="$work/pull-request-sanitizer" GITHUB_ENV="$work/pull-request-sanitizer/env" \
    bash "$script" setup) > /dev/null 2>&1; then
    echo 'a pull request set up a sanitizer configuration'"'"'s objects' >&2
    exit 1
fi
status=0
(cd repo && GITHUB_EVENT_NAME=pull_request RUNNER_TEMP="$work/pull-request-plain" GITHUB_OUTPUT=/dev/null bash "$script" publish) > /dev/null 2>&1 || status=$?
[ "$status" = 2 ] || { echo "a pull request's publish wasn't refused (status $status)" >&2; exit 1; }
# A checker entry is a sanitizer owner's: the plain configuration's archive with one is invalid.
zip -q archive.zip "$checker"
refresh_digest
BUSTER_SANITIZER=none BUSTER_VECTOR_ITEM=n1 check plain-checker no
rm archive.zip
(cd records && zip -q "$work/archive.zip" a/b/*)
refresh_digest
mv tool.tar.gz tool.unavailable
check unavailable-tool no
[ "$(RUNNER_TEMP="$work/unavailable-tool" "$script" /bin/echo direct)" = direct ]
printf 'first-parent object fixtures passed\n'
