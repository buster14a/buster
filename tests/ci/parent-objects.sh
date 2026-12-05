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
git -C repo -c user.name=fixture -c user.email=fixture@example.invalid commit --allow-empty -qm parent
parent=$(git -C repo rev-parse HEAD)
printf 'parent fixture\n' > repo/input
git -C repo add input
git -C repo -c user.name=fixture -c user.email=fixture@example.invalid commit -qm candidate
mv repo history
git clone -q --depth 1 "file://$work/history" repo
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
printf '#!/bin/sh\necho fixture-toolchain\n' > repo/tools/ci/hosted-product.sh
printf 'record\n' > records/a/b/12345678901234567890123456789012345678
(cd records && zip -q "$work/archive.zip" a/b/12345678901234567890123456789012345678)
digest=$(sha256sum < archive.zip)
export PATH="$work/bin:$PATH" FIXTURE="$work" GITHUB_REPOSITORY=owner/project GITHUB_REPOSITORY_ID=42
export GITHUB_SHA="$(git -C repo rev-parse HEAD)" GITHUB_EVENT_NAME=merge_group GITHUB_RUN_ATTEMPT=1
export BUSTER_VECTOR_ITEM=a1 BUSTER_SANITIZER=address BUSTER_SANITIZER_OPTIMIZATION=3 BUSTER_HOST_ARCH=vector
export ImageOS=ubuntu26 ImageVersion=fixture
cat > bin/gh <<'GH'
#!/usr/bin/env bash
set -eu
[ "$1" = api ]
case "$2" in
    "repos/owner/project/actions/workflows/9700x.yml/runs?event=merge_group&status=success&head_sha=$PARENT&per_page=5") cat "$FIXTURE/run.json" ;;
    'repos/owner/project/actions/runs/50/artifacts?name=compiler-objects-vector-address-O3-1&per_page=2') cat "$FIXTURE/artifact.json" ;;
    repos/owner/project/actions/artifacts/60/zip) cat "$FIXTURE/archive.zip" ;;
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
    (cd repo && bash "$script" prepare "$BUSTER_HOSTED_OFFLINE/parent-objects" && bash "$script" setup) > "$RUNNER_TEMP/log" 2>&1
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
test_number=0
for mutation in '.conclusion="failure"' '.status="in_progress"' '.event="pull_request"' '.head_branch="main"' '.head_sha="sibling"' \
    '.repository.id=43' '.head_repository.id=43' '.path=".github/workflows/other.yml"' '.run_attempt=2'; do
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
rm archive.zip
printf 'unexpected entry' > unexpected
zip -q archive.zip unexpected
digest=$(sha256sum < archive.zip)
jq --arg digest "sha256:${digest%% *}" '.artifacts[0].digest=$digest' artifact.good > artifact.json
check unknown-archive-member no
mv tool.tar.gz tool.unavailable
check unavailable-tool no
[ "$(RUNNER_TEMP="$work/unavailable-tool" "$script" /bin/echo direct)" = direct ]
printf 'first-parent object fixtures passed\n'
