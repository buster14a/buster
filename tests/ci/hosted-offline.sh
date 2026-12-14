#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#
# Network-free fixtures for the hosted jobs' offline inputs (#2275): tools/ci/hosted-offline.sh's preparation, handoff
# check and offline apt install, and the offline modes of cached-download.sh, fetch-c-testsuite.sh, fetch-sqlite.sh,
# fetch-raddebugger.sh and hosted-offline.sh lua.
# They cover a cold preparation (a cache miss, through retried failures), a warm one (a hit, with every source gone), a
# consumer through an artifact-shaped copy, a missing file, a bad hash, a changed runner image, the image's packages
# that the closure pins exactly (carried, and moved on another image, #2974), those it needs above the release's
# versions (floors, carried, lifting an older image and leaving a newer one as it is, #4650) and a changed package list.
# apt-get, apt-cache, dpkg-query, sudo and curl are stand-ins; the .debs are real ones that dpkg-deb builds and reads,
# and the mirrors are real Git repositories behind file:// upstreams.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
fail()
{
    printf 'hosted-offline fixture: %s\n' "$*" >&2
    exit 1
}
mkdir -p "$work/tools/ci" "$work/bin" "$work/upstream" "$work/repository" "$work/sources"
cp "$root/tools/ci/hosted-offline.sh" "$root/tools/ci/cached-download.sh" "$root/tools/ci/fetch-c-testsuite.sh" \
    "$root/tools/ci/fetch-sqlite.sh" "$root/tools/ci/fetch-raddebugger.sh" "$work/tools/ci/"
offline="$work/tools/ci/hosted-offline.sh"
packages=$(sed -n 's/^packages=(\(.*\))$/\1/p' "$offline")
[ -n "$packages" ] || fail 'hosted-offline.sh has no package list'

# The pinned download: a stand-in for fetch-corpus.sh's, which reads it through the real cached-download.sh from an
# https URL that the stand-in curl serves. (The baseline runtime's, setup-baseline-runtime.sh's, went with the scalar
# host, #2924.)
mkdir "$work/corpus-tree"
printf 'int x;\n' > "$work/corpus-tree/a.c"
tar -cf "$work/upstream/corpus.tar" -C "$work/corpus-tree" .
digest()
{
    sha256sum "$1" | cut -c 1-64
}
# The real Lua subcommand and its extraction, with only its pinned URL and digest replaced in the copied script.
mkdir -p "$work/lua-tree/lua-5.4.8/src"
printf 'int lua_fixture;\n' > "$work/lua-tree/lua-5.4.8/src/lua.c"
printf 'int luac_fixture;\n' > "$work/lua-tree/lua-5.4.8/src/luac.c"
tar -czf "$work/upstream/lua-5.4.8.tar.gz" -C "$work/lua-tree" lua-5.4.8
lua_digest=$(digest "$work/upstream/lua-5.4.8.tar.gz")
sed -i "s|https://www.lua.org/ftp/lua-5.4.8.tar.gz|https://fixture.invalid/lua-5.4.8.tar.gz|; s/4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae/$lua_digest/" "$offline"
cat > "$work/tools/ci/fetch-corpus.sh" << SCRIPT
#!/usr/bin/env bash
set -euo pipefail
archive=\$(mktemp)
trap 'rm -f "\$archive"' EXIT
bash "\$(dirname "\$0")/cached-download.sh" https://fixture.invalid/corpus.tar $(digest "$work/upstream/corpus.tar") "\$archive"
mkdir -p "\$1"
tar -xf "\$archive" -C "\$1"
test -f "\$1/a.c"
SCRIPT
corpus_digest=$(digest "$work/upstream/corpus.tar")

# c-testsuite's and SQLite's upstreams, at their pinned commits.
git_upstream()
{
    local directory=$1
    git init -q -b main "$directory"
    printf '%s\n' "${@:2}" > "$directory/VERSION"
    printf 'int main(void) { return 0; }\n' > "$directory/00001.c"
    git -C "$directory" add -A
    git -C "$directory" -c user.name=t -c user.email=t@example.com commit -q -m tree
    git -C "$directory" config uploadpack.allowAnySHA1InWant true
}
git_upstream "$work/sources/c-testsuite" suite
git_upstream "$work/sources/sqlite" 3.53.2
export BUSTER_C_TESTSUITE_URL="file://$work/sources/c-testsuite" BUSTER_C_TESTSUITE_COMMIT=$(git -C "$work/sources/c-testsuite" rev-parse HEAD)
export BUSTER_SQLITE_URL="file://$work/sources/sqlite" BUSTER_SQLITE_COMMIT=$(git -C "$work/sources/sqlite" rev-parse HEAD)
# The RAD Debugger's, with the files fetch-raddebugger.sh requires of its tree.
git init -q -b main "$work/sources/raddebugger"
for file in raddbg/raddbg_main.c radbin/radbin_main.c raddbg_server/raddbg_server_main.c linker/lnk.c metagen/metagen_main.c \
    third_party/blake3/blake3_avx512_x86-64_unix.S; do
    mkdir -p "$work/sources/raddebugger/src/$(dirname "$file")"
    printf 'int unit;\n' > "$work/sources/raddebugger/src/$file"
done
git -C "$work/sources/raddebugger" add -A
git -C "$work/sources/raddebugger" -c user.name=t -c user.email=t@example.com commit -q -m tree
git -C "$work/sources/raddebugger" config uploadpack.allowAnySHA1InWant true
export BUSTER_RADDEBUGGER_URL="file://$work/sources/raddebugger" BUSTER_RADDEBUGGER_COMMIT=$(git -C "$work/sources/raddebugger" rev-parse HEAD)

# The runner image's packages (FIXTURE/status: NAME ARCH VERSION [DEPENDS]) and the archive's .debs, real ones. The image
# has the list's toolchain packages and the RAD Debugger's build packages, an older zstd, and libimage, which tcl8.6 needs
# at a version the release's own meets, so the bundle doesn't hold it. It also has libpinned, which tcl8.6-dev pins
# exactly, as the real tcl8.6-dev pins the image's libtcl8.6 (and libc6-dbg pinned its libc6, #2974), and pinner, which
# pins libpinned exactly: the bundle must carry both. And it has libfloor 1.2, an update of the release's 1.0, which tcc
# needs at least (as mesa 26.2.4 needs libdrm2 2.4.134 where the release has 2.4.131, #4650), and libfloor-common 1.2,
# which libfloor 1.2 needs in turn: the bundle must carry both, so that an image with the release's versions installs it.
make_deb()
{
    local name=$1 version=$2 architecture=$3 depends=${4:-} directory="$work/debs/$1"
    mkdir -p "$directory/DEBIAN"
    {
        printf 'Package: %s\nVersion: %s\nArchitecture: %s\nMaintainer: fixture <fixture@example.com>\n' "$name" "$version" "$architecture"
        [ -z "$depends" ] || printf 'Depends: %s\n' "$depends"
        printf 'Description: fixture\n'
    } > "$directory/DEBIAN/control"
    dpkg-deb --root-owner-group --build "$directory" "$work/repository/${name}_${version}_${architecture}.deb" > /dev/null
}
native=$(dpkg --print-architecture)
image_status()
{
    local name
    for name in gcc g++ binutils libc6-dev libzstd-dev libxml2-dev zlib1g-dev pkg-config libfreetype-dev libx11-dev libxext-dev libxfixes-dev \
        libxrandr-dev libgl-dev libegl-dev; do
        printf '%s %s 1.0\n' "$name" "$native"
    done
    printf 'zstd %s 1.0\nlibimage %s 1.0\n' "$native" "$native"
    pinned_status 1.0
    floor_status 1.2
}
# libpinned and pinner at VERSION, as an image of the rollout has them.
pinned_status()
{
    printf 'libpinned %s %s\npinner %s %s libpinned (= %s)\n' "$native" "$1" "$native" "$1" "$1"
}
# The image's status with libpinned and pinner at VERSION instead.
moved_status()
{
    image_status | grep -v -e '^libpinned ' -e '^pinner '
    pinned_status "$1"
}
# libfloor and libfloor-common at VERSION, as an image of the rollout has them.
floor_status()
{
    printf 'libfloor %s %s libfloor-common (>= %s)\nlibfloor-common %s %s\n' "$native" "$1" "$1" "$native" "$1"
}
# The image's status with libfloor and libfloor-common at VERSION instead.
floor_moved_status()
{
    image_status | grep -v -e '^libfloor ' -e '^libfloor-common '
    floor_status "$1"
}
make_deb gdb 2.0 "$native" 'libgdbdep (>= 2.0), gdb-common (= 2.0)'
make_deb libgdbdep 2.0 "$native"
make_deb gdb-common 2.0 all
make_deb tcc 2.0 "$native" 'libfloor (>= 1.2)'
make_deb linux-perf 2.0 "$native"
make_deb qemu-user 1:2.0 "$native"
make_deb tcl8.6 2.0 "$native" 'libimage (>= 0.5)'
make_deb tcl8.6-dev 2.0 "$native" 'tcl8.6 (= 2.0), libpinned (= 1.0)'
make_deb zstd 1.1 "$native"
make_deb libpinned 1.0 "$native"
make_deb pinner 1.0 "$native" 'libpinned (= 1.0)'
# The release's libimage, libfloor and libfloor-common, and the updates' libfloor and libfloor-common.
make_deb libimage 1.0 "$native"
make_deb libfloor 1.0 "$native" 'libfloor-common (>= 1.0)'
make_deb libfloor-common 1.0 "$native"
make_deb libfloor 1.2 "$native" 'libfloor-common (>= 1.2)'
make_deb libfloor-common 1.2 "$native"
# Whether the status has NAME at VERSION.
installed_at()
{
    awk -v name="$1" -v version="$2" '$1 == name && $3 == version { found = 1 } END { exit !found }' "$work/status"
}

# Stand-ins: sudo runs its command; getent resolves every name but FIXTURE/unresolvable's, unless pinned; curl answers DNS over
# HTTPS with 192.0.2.7, serves FIXTURE/upstream and fails FIXTURE/fail-curl times first; dpkg-query reads
# FIXTURE/status; apt-cache madison lists the archive's versions; apt-get updates (failing FIXTURE/fail-update times
# first), downloads a closure from the archive or NAME=VERSION .debs into the working directory, or installs .debs given
# by path, checking their dependencies against the status and each other, the installed packages' versioned
# dependencies on them, and that nothing is downgraded without --allow-downgrades. Every request is logged.
cat > "$work/bin/sudo" << 'SH'
#!/usr/bin/env bash
exec "$@"
SH
cat > "$work/bin/getent" << 'SH'
#!/usr/bin/env bash
# A pinned name resolves, as /etc/hosts makes it.
grep -q " ${!#}\$" "$BUSTER_HOSTED_HOSTS_FILE" 2> /dev/null || ! grep -qxF "${!#}" "$FIXTURE/unresolvable" 2> /dev/null
SH
cat > "$work/bin/curl" << 'SH'
#!/usr/bin/env bash
set -euo pipefail
output='' url=''
while [ $# -gt 0 ]; do
    case "$1" in
        --output) output=$2; shift ;;
        https://*|http://*) url=$1 ;;
    esac
    shift
done
printf '%s\n' "$url" >> "$FIXTURE/curl-requests"
if [[ "$url" = https://cloudflare-dns.com/dns-query\?* ]]; then
    printf '{"Status":0,"Answer":[{"name":"x","type":1,"data": "192.0.2.7"}]}\n'
    exit 0
fi
count=$(cat "$FIXTURE/fail-curl" 2> /dev/null || echo 0)
if [ "$count" -gt 0 ]; then
    echo $((count - 1)) > "$FIXTURE/fail-curl"
    exit 7
fi
[ -f "$FIXTURE/upstream/${url##*/}" ] || exit 22
cp "$FIXTURE/upstream/${url##*/}" "$output"
SH
cat > "$work/bin/dpkg-query" << 'SH'
#!/usr/bin/env bash
# --show [--showformat=FORMAT] [NAME[:ARCH]...]: every package of the status when no name is given.
set -euo pipefail
shopt -u patsub_replacement 2> /dev/null || true
format='${db:Status-Status} ${Package}:${Architecture} ${Version}\n'
names=()
for argument in "$@"; do
    case "$argument" in
        --show) ;;
        --showformat=*) format=${argument#*=} ;;
        -*) echo "dpkg-query stand-in: unexpected option $argument" >&2; exit 2 ;;
        *) names+=("$argument") ;;
    esac
done
found=false
while read -r name arch version depends; do
    if [ "${#names[@]}" -gt 0 ]; then
        match=false
        for wanted in "${names[@]}"; do
            if [ "${wanted%%:*}" = "$name" ] && { [[ "$wanted" != *:* ]] || [ "${wanted#*:}" = "$arch" ]; }; then
                match=true
            fi
        done
        [ "$match" = true ] || continue
    fi
    found=true
    line=${format//'${db:Status-Status}'/installed}
    line=${line//'${Package}'/$name}
    line=${line//'${Architecture}'/$arch}
    line=${line//'${Version}'/$version}
    line=${line//'${Pre-Depends}'/}
    line=${line//'${Depends}'/$depends}
    printf '%b' "$line"
done < "$FIXTURE/status"
[ "$found" = true ] || [ "${#names[@]}" -eq 0 ] || { echo "dpkg-query: no packages found matching ${names[*]}" >&2; exit 1; }
SH
cat > "$work/bin/apt-cache" << 'SH'
#!/usr/bin/env bash
# madison NAME...: each version of NAME that the archive (FIXTURE/repository) has, as apt-cache prints them.
set -euo pipefail
printf '%s\n' "$*" >> "$FIXTURE/apt-cache-requests"
[ "${1:-}" = madison ] || { echo "apt-cache stand-in: unexpected command ${1:-}" >&2; exit 100; }
shift
for name in "$@"; do
    find "$FIXTURE/repository" -name "${name}_*.deb" -print0 | while IFS= read -r -d '' deb; do
        read -r package version architecture <<< "$(dpkg-deb --show --showformat='${Package} ${Version} ${Architecture}' "$deb")"
        printf '%10s | %s | file:%s fixture/main %s Packages\n' "$package" "$version" "$FIXTURE/repository" "$architecture"
    done
done
SH
cat > "$work/bin/apt-get" << 'SH'
#!/usr/bin/env bash
set -euo pipefail
printf '%s\n' "$*" >> "$FIXTURE/apt-requests"
command='' simulate=false download_only=false no_download=false allow_downgrades=false archives='' lists='' config='' arguments=()
while [ $# -gt 0 ]; do
    case "$1" in
        -o) case "$2" in Dir::Cache::archives=*) archives=${2#*=} ;; Dir::State::Lists=*) lists=${2#*=} ;; esac; shift ;;
        -c) config=$2; shift ;;
        --simulate) simulate=true ;;
        --download-only) download_only=true ;;
        --no-download) no_download=true ;;
        --allow-downgrades) allow_downgrades=true ;;
        --yes|--no-install-recommends|--no-remove) ;;
        update|install|download) command=$1 ;;
        -*) echo "apt-get stand-in: unexpected option $1" >&2; exit 100 ;;
        *) arguments+=("$1") ;;
    esac
    shift
done
status_version()
{
    awk -v name="$1" '$1 == name { print $3 }' "$FIXTURE/status"
}
fail_count()
{
    local count
    count=$(cat "$FIXTURE/$1" 2> /dev/null || echo 0)
    if [ "$count" -gt 0 ]; then
        echo $((count - 1)) > "$FIXTURE/$1"
        echo "apt-get stand-in: Temporary failure resolving 'archive.ubuntu.com'" >&2
        exit 100
    fi
}
if [ "$command" = update ]; then
    fail_count fail-update
    exit 0
fi
if [ "$command" = download ]; then
    for argument in "${arguments[@]}"; do
        deb=$(find "$FIXTURE/repository" -name "${argument%%=*}_${argument#*=}_*.deb" -print -quit)
        [ -n "$deb" ] || { echo "E: Can't find a source to download version '${argument#*=}' of '${argument%%=*}'" >&2; exit 100; }
        cp "$deb" .
    done
    exit 0
fi
[ "$command" = install ] || { echo 'apt-get stand-in: no command' >&2; exit 100; }
if [ "$download_only" = true ]; then
    fail_count fail-download
    [ -d "$archives/partial" ] || { echo 'apt-get stand-in: no partial directory' >&2; exit 100; }
    # The closure: each requested package, and its dependencies, that the image lacks or has older.
    declare -A seen=()
    queue=("${arguments[@]}")
    while [ "${#queue[@]}" -gt 0 ]; do
        name=${queue[0]}
        queue=("${queue[@]:1}")
        [ -z "${seen[$name]:-}" ] || continue
        seen[$name]=1
        deb=$(find "$FIXTURE/repository" -name "${name}_*.deb" -print -quit)
        installed=$(status_version "$name")
        if [ -z "$deb" ]; then
            [ -n "$installed" ] || { echo "apt-get stand-in: unable to locate $name" >&2; exit 100; }
            continue
        fi
        version=$(dpkg-deb --show --showformat='${Version}' "$deb")
        if [ -n "$installed" ] && dpkg --compare-versions "$installed" ge "$version"; then
            continue
        fi
        cp "$deb" "$archives/"
        for dependency in $(dpkg-deb --show --showformat='${Depends}' "$deb" | tr ',' '\n' | sed 's/(.*)//; s/[[:space:]]//g'); do
            queue+=("$dependency")
        done
    done
    exit 0
fi
# An install of .debs by path: no download, no package lists, and every dependency installed or among them.
[ "$no_download" = true ] || { echo 'apt-get stand-in: a consumer install must not download' >&2; exit 100; }
# Without the image's post-dpkg hooks (PackageKit's gdbus call and needrestart).
[ -n "$config" ] && grep -Fxq '#clear DPkg::Post-Invoke;' "$config" || { echo "apt-get stand-in: an install that keeps the image's DPkg::Post-Invoke hooks" >&2; exit 100; }
[ -d "$lists" ] && [ -z "$(find "$lists" -mindepth 1 ! -name partial -print -quit)" ] || { echo 'apt-get stand-in: package lists in use' >&2; exit 100; }
declare -A versions=()
for deb in "${arguments[@]}"; do
    [[ "$deb" = /* && -f "$deb" ]] || { echo "apt-get stand-in: no such file $deb" >&2; exit 100; }
    [ "$(dirname "$deb")" = "$archives" ] || [ "$simulate" = true ] || { echo "E: Internal Error, Pathname to install is not absolute" >&2; exit 100; }
    read -r name version <<< "$(dpkg-deb --show --showformat='${Package} ${Version}' "$deb")"
    versions[$name]=$version
    installed=$(status_version "$name")
    if [ -n "$installed" ] && dpkg --compare-versions "$version" lt "$installed" && [ "$allow_downgrades" = false ]; then
        echo 'E: Packages were downgraded and -y was used without --allow-downgrades.' >&2
        exit 100
    fi
done
# An installed package that one of them would no longer satisfy (a version it depends on exactly, at least or below)
# would have to go, which --no-remove refuses.
while read -r name _ _ depends; do
    [ -z "${versions[$name]:-}" ] || continue
    while read -r dependency; do
        if [[ "$dependency" =~ ^[[:space:]]*([^[:space:]\(]+)[[:space:]]*\((<<|<=|=|>=|>>)[[:space:]]*([^\)]*)\) ]] && [ -n "${versions[${BASH_REMATCH[1]}]:-}" ]; then
            dpkg --compare-versions "${versions[${BASH_REMATCH[1]}]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}" || { echo "apt-get stand-in: the installed $name depends on $dependency" >&2; exit 100; }
        fi
    done < <(tr ',' '\n' <<< "$depends")
done < "$FIXTURE/status"
for deb in "${arguments[@]}"; do
    while read -r dependency; do
        [ -n "$dependency" ] || continue
        name=${dependency%%(*}
        name=${name//[[:space:]]/}
        have=${versions[$name]:-$(status_version "$name")}
        [ -n "$have" ] || { echo "apt-get stand-in: $(basename "$deb") depends on $name, which is not installable" >&2; exit 100; }
        if [[ "$dependency" =~ \((<<|<=|=|>=|>>)[[:space:]]*([^\)]*)\) ]]; then
            dpkg --compare-versions "$have" "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" || { echo "apt-get stand-in: unmet $dependency" >&2; exit 100; }
        fi
    done < <(dpkg-deb --show --showformat='${Depends}\n' "$deb" | tr ',' '\n')
done
[ "$simulate" = false ] || exit 0
for deb in "${arguments[@]}"; do
    read -r name version architecture <<< "$(dpkg-deb --show --showformat='${Package} ${Version} ${Architecture}' "$deb")"
    depends=$(dpkg-deb --show --showformat='${Depends}' "$deb")
    awk -v name="$name" '$1 != name' "$FIXTURE/status" > "$FIXTURE/status.new"
    printf '%s %s %s%s\n' "$name" "$architecture" "$version" "${depends:+ $depends}" >> "$FIXTURE/status.new"
    mv "$FIXTURE/status.new" "$FIXTURE/status"
done
mkdir -p "$archives/partial"
: > "$archives/lock"
SH
chmod +x "$work/bin/"*
export FIXTURE="$work" PATH="$work/bin:$PATH" BUSTER_HOSTED_RETRY_SECONDS=0 ImageOS=ubuntu26 ImageVersion=20261101.1
export BUSTER_HOSTED_HOSTS_FILE="$work/hosts"
unset BUSTER_CI_CACHE BUSTER_CI_OFFLINE GITHUB_STEP_SUMMARY GITHUB_ENV
image_status > "$work/status"
bundle="$work/bundle"
requests()
{
    cat "$work/$1" 2> /dev/null | grep -c . || true
}
reset_requests()
{
    rm -f "$work/apt-requests" "$work/apt-cache-requests" "$work/curl-requests"
}
hide_sources()
{
    mv "$work/upstream" "$work/upstream.hidden"
    mv "$work/sources" "$work/sources.hidden"
}
restore_sources()
{
    mv "$work/upstream.hidden" "$work/upstream"
    mv "$work/sources.hidden" "$work/sources"
}

# The keys: apt's names the package list and the image, ci's the pinning scripts, including Lua's owner.
keys=$(bash "$offline" keys)
grep -qx 'apt-key=hosted-apt-v3-ubuntu26-20261101.1-[0-9a-f]\{16\}' <<< "$keys" || fail "unexpected apt key: $keys"
grep -qx 'ci-key=hosted-ci-v1-[0-9a-f]\{16\}' <<< "$keys" || fail "unexpected ci key: $keys"
[ "$(ImageVersion=20261108.2 bash "$offline" keys | grep '^ci-key=')" = "$(grep '^ci-key=' <<< "$keys")" ] || fail 'the image changed the ci key'
[ "$(ImageVersion=20261108.2 bash "$offline" keys | grep '^apt-key=')" != "$(grep '^apt-key=' <<< "$keys")" ] || fail 'the image did not change the apt key'
if ImageVersion='' bash "$offline" keys > /dev/null 2>&1; then fail 'keys without the runner image'; fi
if ImageOS='a b' bash "$offline" keys > /dev/null 2>&1; then fail 'keys with an unsafe image name'; fi
cp "$offline" "$work/offline-pinned.sh"
sed -i 's|https://fixture.invalid/lua-5.4.8.tar.gz|https://fixture.invalid/changed-lua.tar.gz|' "$offline"
[ "$(bash "$offline" keys | grep '^ci-key=')" != "$(grep '^ci-key=' <<< "$keys")" ] || fail 'the Lua pin did not change the ci key'
cp "$work/offline-pinned.sh" "$offline"

# A cache miss: every input acquired once, through two failed package-list updates and a failed download.
echo 2 > "$work/fail-update"
echo 1 > "$work/fail-curl"
reset_requests
bash "$offline" prepare "$bundle" 2> "$work/log" || { cat "$work/log" >&2; fail 'a cold preparation failed'; }
for input in apt corpus c-testsuite sqlite raddebugger lua; do
    grep -q "input=$input source=network" "$work/log" || fail "$input was not acquired"
done
grep -q 'apt-get update failed with status 100 (attempt 2 of 3)' "$work/log" || fail 'the update was not retried'
test ! -e "$work/hosts" || fail 'a name that resolves was pinned'
grep -q 'acquiring corpus failed (attempt 1 of 3)' "$work/log" || fail 'the download was not retried'
[ "$(grep -c '^-o Acquire::Retries=3 update$' "$work/apt-requests")" = 3 ] || fail 'the lists were not updated three times'
[ "$(grep -c -- '--download-only' "$work/apt-requests")" = 1 ] || fail 'the closure was not downloaded once'
[ "$(grep -c -- '--simulate' "$work/apt-requests")" = 1 ] || fail 'the closure was not checked offline'
[ "$(sort "$work/curl-requests" | uniq -d | grep -c .)" = 1 ] || fail 'a download other than the retried one was requested twice'
manifest="$bundle/apt/MANIFEST"
[ "$(head -n 1 "$manifest")" = 'format buster-hosted-apt 3' ] || fail 'the manifest has no format'
grep -qx "runner ubuntu26 20261101.1 .* $native" "$manifest" || fail 'the manifest does not record the runner'
grep -qx "request $packages" "$manifest" || fail 'the manifest does not record the package list'
for name in gdb libgdbdep tcc linux-perf qemu-user tcl8.6 tcl8.6-dev zstd; do
    grep -q "^bundle $name:$native " "$manifest" || fail "the bundle lacks $name"
done
# The image's libpinned, which tcl8.6-dev pins, and pinner, which pins it in turn, carried at the image's versions.
grep -q 'carrying libpinned=1.0: ' "$work/log" && grep -q 'carrying pinner=1.0: ' "$work/log" || fail 'the pinned image packages were not carried'
grep -q "^bundle libpinned:$native 1.0 " "$manifest" && grep -q "^bundle pinner:$native 1.0 " "$manifest" || fail 'the bundle lacks the carried packages'
# The image's libfloor, which tcc needs above the release's version, and libfloor-common, which it needs in turn, carried
# at the image's versions, beside them; libimage, which tcl8.6 needs at a version the release's own meets, is not.
grep -q 'carrying libfloor=1.2: the closure needs at least this image'"'"'s version of it, above the release'"'"'s 1.0$' "$work/log" &&
    grep -q 'carrying libfloor-common=1.2: ' "$work/log" || fail 'the floors were not carried'
grep -q "^bundle libfloor:$native 1.2 " "$manifest" && grep -q "^bundle libfloor-common:$native 1.2 " "$manifest" || fail 'the bundle lacks the floors'
[ "$(grep -c '^-o Acquire::Retries=3 download ' "$work/apt-requests")" = 2 ] || fail 'the carried packages were not downloaded once each'
[[ " $packages " != *' valgrind '* ]] && ! grep -q valgrind "$manifest" || fail 'valgrind is still in the package list or the bundle'

grep -q '^bundle gdb-common:all 2.0 [0-9a-f]\{64\} gdb-common_2.0_all.deb$' "$manifest" || fail 'the bundle lacks gdb-common'
grep -qx "bundle qemu-user:$native 1:2.0 [0-9a-f]\{64\} qemu-user_1:2.0_$native.deb" "$manifest" || fail 'qemu-user is not recorded as dpkg-deb reads it'
for name in gcc g++ binutils libc6-dev libzstd-dev libxml2-dev zlib1g-dev pkg-config libfreetype-dev libx11-dev libxext-dev libxfixes-dev \
    libxrandr-dev libgl-dev libegl-dev; do
    grep -qx "image $name:$native 1.0" "$manifest" || fail "the image's $name is not recorded"
done
! grep -q 'libimage' "$manifest" || fail 'a dependency the image satisfies was recorded'
[ -z "$(find "$bundle/ci" -name '*.lock' -print -quit)" ] || fail 'lock files were published'
[ -z "$(find "$work" -maxdepth 1 -name 'bundle.apt.*' -print -quit)" ] || fail 'the apt staging directory survived'
test -f "$bundle/ci/downloads/$corpus_digest" || fail 'the corpus is not in the bundle'
test -f "$bundle/ci/downloads/$lua_digest" || fail 'Lua is not in the bundle'
git -C "$bundle/ci/c-testsuite.git" cat-file -e "refs/pinned/$BUSTER_C_TESTSUITE_COMMIT^{commit}" || fail 'the c-testsuite mirror lacks its commit'
git -C "$bundle/ci/sqlite.git" cat-file -e "refs/pinned/$BUSTER_SQLITE_COMMIT^{commit}" || fail 'the SQLite mirror lacks its commit'
git -C "$bundle/ci/raddebugger.git" cat-file -e "refs/pinned/$BUSTER_RADDEBUGGER_COMMIT^{commit}" || fail 'the RAD Debugger mirror lacks its commit'

# A cache hit: with every source gone, nothing is requested and every input is the cache's.
hide_sources
reset_requests
bash "$offline" prepare "$bundle" 2> "$work/log" || { cat "$work/log" >&2; fail 'a warm preparation failed'; }
for input in apt corpus c-testsuite sqlite raddebugger lua; do
    grep -q "input=$input source=cache" "$work/log" || fail "$input did not come from the cache"
done
[ "$(requests apt-requests)" = 0 ] && [ "$(requests curl-requests)" = 0 ] || fail 'a warm preparation made a request'
cp -a "$bundle" "$work/prepared"

# A consumer, after the artifact's round trip (regular files alone, empty directories and modes lost), on the image the
# bundle was resolved on: the .debs install with no download and no lists, and every input reads offline.
consume()
{
    rm -rf -- "$work/consumer"
    (cd "$work/prepared" && find . -type f -print0) | while IFS= read -r -d '' file; do
        mkdir -p "$work/consumer/$(dirname "$file")"
        cp "$work/prepared/$file" "$work/consumer/$file"
        chmod 644 "$work/consumer/$file"
    done
}
offline_env()
{
    BUSTER_CI_CACHE="$work/consumer/ci" BUSTER_CI_OFFLINE=1 "$@"
}
read_inputs()
{
    rm -rf -- "$work/read"
    mkdir "$work/read"
    offline_env bash "$work/tools/ci/fetch-corpus.sh" "$work/read/corpus" > /dev/null &&
        offline_env bash "$work/tools/ci/fetch-c-testsuite.sh" "$work/read/c-testsuite" &&
        offline_env bash "$work/tools/ci/fetch-sqlite.sh" "$work/read/sqlite" &&
        offline_env bash "$work/tools/ci/fetch-raddebugger.sh" "$work/read/raddebugger" &&
        offline_env bash "$offline" lua "$work/read/lua"
}
consume
reset_requests
export GITHUB_STEP_SUMMARY="$work/summary"
bash "$offline" verify "$work/consumer" 2> "$work/log" || { cat "$work/log" >&2; fail 'a consumer rejected the handoff'; }
bash "$offline" apt-install "$work/consumer" > "$work/install.log" 2> "$work/log" || { cat "$work/log" >&2; fail 'the offline install failed'; }
! grep -q '::warning' "$work/log" || fail 'the bundle'"'"'s own image was warned about'
[ "$(requests apt-requests)" = 1 ] && grep -q -- '--no-download' "$work/apt-requests" || fail 'the consumer did more than one offline install'
for name in gdb libgdbdep gdb-common tcc linux-perf tcl8.6 tcl8.6-dev; do
    installed_at "$name" 2.0 || fail "$name was not installed"
done
installed_at qemu-user 1:2.0 || fail 'qemu-user was not installed'
installed_at zstd 1.1 || fail 'zstd was not upgraded'
installed_at libpinned 1.0 && installed_at pinner 1.0 && installed_at libfloor 1.2 && installed_at libfloor-common 1.2 ||
    fail 'the carried packages moved on their own image'
[ "$(requests apt-cache-requests)" = 0 ] || fail 'a consumer read the package lists'
grep -q -- '--allow-downgrades --no-remove' "$work/apt-requests" || fail 'the install would refuse a carried package'"'"'s downgrade, or remove the image'"'"'s packages'
grep -qx "| \`zstd:$native\` | \`1.1\` | the bundle (the image had 1.0) |" "$work/summary" || fail 'the summary does not show the upgraded zstd'
grep -qx "| \`tcl8.6-dev:$native\` | \`2.0\` | the bundle |" "$work/summary" || fail 'the summary does not list the bundle'"'"'s versions'
grep -qx "| \`gcc:$native\` | \`1.0\` | the runner image |" "$work/summary" || fail 'the summary does not list the image'"'"'s versions'
read_inputs || fail 'a consumer could not read its inputs offline'
test -f "$work/read/corpus/a.c" && test -f "$work/read/c-testsuite/00001.c" && test -f "$work/read/sqlite/VERSION" &&
    test -f "$work/read/raddebugger/src/linker/lnk.c" || fail 'an input was not read'
test -f "$work/read/lua/src/lua.c" && test -f "$work/read/lua/src/luac.c" || fail 'the Lua tree was not extracted'
[ "$(requests curl-requests)" = 0 ] || fail 'a consumer downloaded'
unset GITHUB_STEP_SUMMARY

# A missing file: the handoff is rejected before anything is installed, and nothing is fetched in its place.
consume
image_status > "$work/status"
reset_requests
rm "$work/consumer/apt/tcc_2.0_$native.deb"
if bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log"; then fail 'a missing .deb was installed around'; fi
grep -q "tcc_2.0_$native.deb is missing" "$work/log" || fail 'the missing .deb was not named'
[ "$(requests apt-requests)" = 0 ] || fail 'apt-get ran without a complete bundle'
consume
rm "$work/consumer/ci/downloads/$corpus_digest"
if offline_env bash "$work/tools/ci/fetch-corpus.sh" "$work/read/missing" 2> "$work/log"; then fail 'a missing corpus was read'; fi
grep -q 'forbids downloading it' "$work/log" || fail 'the missing corpus was not reported'
rm "$work/consumer/ci/downloads/$lua_digest"
if offline_env bash "$offline" lua "$work/read/missing-lua" 2> "$work/log"; then fail 'a missing Lua archive was read'; fi
grep -q 'forbids downloading it' "$work/log" || fail 'the missing Lua archive was not reported'
test ! -e "$work/read/missing-lua" || fail 'a missing Lua archive was extracted'
rm -rf "$work/consumer/ci/sqlite.git"
if offline_env bash "$work/tools/ci/fetch-sqlite.sh" "$work/read/no-sqlite" 2> "$work/log"; then fail 'a missing mirror was fetched around'; fi
grep -q 'forbids fetching it' "$work/log" || fail 'the missing mirror was not reported'
test ! -e "$work/consumer/ci/sqlite.git" || fail 'an offline fetch created a mirror'
rm -rf "$work/consumer/ci/raddebugger.git"
if offline_env bash "$work/tools/ci/fetch-raddebugger.sh" "$work/read/no-raddebugger" 2> "$work/log"; then fail 'a missing RAD Debugger mirror was fetched around'; fi
grep -q 'forbids fetching it' "$work/log" || fail 'the missing RAD Debugger mirror was not reported'
test ! -e "$work/consumer/ci/raddebugger.git" || fail 'an offline fetch created a RAD Debugger mirror'
[ "$(requests curl-requests)" = 0 ] || fail 'a missing file was downloaded'
printf 'stray\n' > "$work/consumer/apt/stray.deb"
if bash "$offline" verify "$work/consumer" 2> "$work/log"; then fail 'an unlisted .deb was accepted'; fi
grep -q "holds stray.deb, which its MANIFEST doesn't list" "$work/log" || fail 'the unlisted .deb was not named'

# A bad hash: rejected, kept as it is, and never downloaded again by a consumer.
consume
printf 'tampered\n' >> "$work/consumer/apt/gdb_2.0_$native.deb"
if bash "$offline" verify "$work/consumer" 2> "$work/log"; then fail 'a tampered .deb was accepted'; fi
grep -q "gdb_2.0_$native.deb does not match its SHA-256" "$work/log" || fail 'the tampered .deb was not named'
consume
printf 'tampered\n' > "$work/consumer/ci/downloads/$corpus_digest"
if offline_env bash "$work/tools/ci/fetch-corpus.sh" "$work/read/tampered" 2> "$work/log"; then fail 'a tampered corpus was read'; fi
[ "$(cat "$work/consumer/ci/downloads/$corpus_digest")" = tampered ] || fail 'an offline read replaced the tampered copy'
printf 'tampered\n' > "$work/consumer/ci/downloads/$lua_digest"
if offline_env bash "$offline" lua "$work/read/tampered-lua" 2> "$work/log"; then fail 'a tampered Lua archive was read'; fi
[ "$(cat "$work/consumer/ci/downloads/$lua_digest")" = tampered ] || fail 'an offline Lua read replaced the tampered copy'
test ! -e "$work/read/tampered-lua" || fail 'a tampered Lua archive was extracted'
find "$work/consumer/ci/c-testsuite.git/objects" -type f ! -name '*.idx' -exec sh -c 'printf garbage > "$1"' _ {} \;
if offline_env bash "$work/tools/ci/fetch-c-testsuite.sh" "$work/read/tampered-suite" 2> "$work/log"; then cat "$work/log" >&2; fail 'a tampered mirror was read'; fi
grep -q 'forbids fetching it' "$work/log" || fail 'the tampered mirror was not reported'
[ "$(requests curl-requests)" = 0 ] || fail 'a tampered file was downloaded'
for value in 2 yes; do
    if BUSTER_CI_CACHE="$work/consumer/ci" BUSTER_CI_OFFLINE=$value bash "$work/tools/ci/cached-download.sh" https://fixture.invalid/corpus.tar "$corpus_digest" "$work/read/x" 2> /dev/null; then
        fail "BUSTER_CI_OFFLINE=$value was accepted"
    fi
done
if BUSTER_CI_OFFLINE=1 bash "$work/tools/ci/cached-download.sh" https://fixture.invalid/corpus.tar "$corpus_digest" "$work/read/x" 2> /dev/null; then fail 'offline without a bundle downloaded'; fi
if BUSTER_CI_OFFLINE=1 bash "$work/tools/ci/fetch-c-testsuite.sh" "$work/read/no-bundle" 2> /dev/null; then fail 'an offline fetch without a bundle fetched'; fi
[ "$(requests curl-requests)" = 0 ] || fail 'an offline read without a bundle downloaded'

# The preparation repairs what it finds missing or altered, and acquires nothing else.
restore_sources
cp -a "$work/prepared" "$work/damaged"
rm "$work/damaged/apt/tcc_2.0_$native.deb"
printf 'tampered\n' > "$work/damaged/ci/downloads/$corpus_digest"
reset_requests
bash "$offline" prepare "$work/damaged" 2> "$work/log" || { cat "$work/log" >&2; fail 'a damaged bundle was not repaired'; }
grep -q 'input=apt source=network reason=.*tcc_2.0.* is missing' "$work/log" || fail 'the missing .deb was not the reason'
grep -q 'input=corpus source=network' "$work/log" || fail 'the tampered corpus was not acquired again'
for input in c-testsuite sqlite raddebugger lua; do
    grep -q "input=$input source=cache" "$work/log" || fail "the intact $input was acquired again"
done
[ "$(grep -c . "$work/curl-requests")" = 1 ] && grep -q 'corpus.tar' "$work/curl-requests" || fail 'the repair downloaded more than the corpus'
bash "$offline" verify "$work/damaged" 2> /dev/null || fail 'the repaired bundle does not check out'

# A changed runner image: the preparation resolves the closure again, and the rest stays the cache's.
cp -a "$work/prepared" "$work/rolled"
reset_requests
ImageVersion=20261108.2 bash "$offline" prepare "$work/rolled" 2> "$work/log" || { cat "$work/log" >&2; fail 'a new image'"'"'s preparation failed'; }
grep -q 'input=apt source=network reason=it was resolved on runner image ubuntu26 20261101.1 ' "$work/log" || fail 'the image change was not the reason'
grep -qx "runner ubuntu26 20261108.2 .* $native" "$work/rolled/apt/MANIFEST" || fail 'the new image was not recorded'
for input in corpus c-testsuite sqlite raddebugger lua; do
    grep -q "input=$input source=cache" "$work/log" || fail "$input was acquired again for a new image"
done
[ "$(requests curl-requests)" = 0 ] || fail 'a new image downloaded the pinned files'

# A consumer drawn on another image, as during a rollout: it installs the bundle, warns, and reports the image's own
# packages that differ; where the closure no longer installs there, it fails, naming both images.
consume
image_status | sed "s/^gcc $native 1.0$/gcc $native 1.1/" > "$work/status"
export GITHUB_STEP_SUMMARY="$work/summary"
: > "$work/summary"
ImageVersion=20261108.2 bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log" || { cat "$work/log" >&2; fail 'another image'"'"'s consumer failed'; }
grep -q "::warning title=Offline hosted inputs::this runner's image (ubuntu26 20261108.2 .*) is not the one the apt bundle was resolved on" "$work/log" || fail 'the image change was not warned about'
grep -q "gcc:$native is the runner image's 1.1, not the recorded 1.0" "$work/log" || fail 'the image'"'"'s different gcc was not reported'
grep -qx "| \`gcc:$native\` | \`1.1\` | the runner image (recorded 1.0) |" "$work/summary" || fail 'the summary does not show the difference'
consume
image_status | grep -v '^libimage ' > "$work/status"
if ImageVersion=20261108.2 bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log"; then fail 'a closure that does not install on another image succeeded'; fi
grep -q 'resolved on runner image ubuntu26 20261101.1 .*, do not install on this one (ubuntu26 20261108.2 ' "$work/log" || fail 'the failure does not name both images'
consume
image_status | sed "s/^gcc $native 1.0$/gcc $native 1.1/" > "$work/status"
if bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log"; then fail 'the bundle'"'"'s own image with another gcc was accepted'; fi
grep -q "gcc:$native is installed at 1.1, not at the recorded 1.0" "$work/log" || fail 'the changed gcc was not named'

# #2974: another image of the rollout has moved libpinned, which tcl8.6-dev pins, and pinner with it. The bundle carries
# both, so they move to its versions, down from a newer image and up from an older one, and the step summary says so.
for moved in 1.1 0.9; do
    consume
    moved_status "$moved" > "$work/status"
    : > "$work/summary"
    ImageVersion=20261108.2 bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log" || { cat "$work/log" >&2; fail "an image with libpinned $moved could not install the bundle"; }
    installed_at libpinned 1.0 && installed_at pinner 1.0 && installed_at tcl8.6-dev 2.0 || fail "the carried packages did not replace the image's $moved"
    grep -qx "| \`libpinned:$native\` | \`1.0\` | the bundle (the image had $moved) |" "$work/summary" || fail "the summary does not show the image's libpinned $moved"
    grep -qx "| \`pinner:$native\` | \`1.0\` | the bundle (the image had $moved) |" "$work/summary" || fail "the summary does not show the image's pinner $moved"
done
# #4650: an older image of the rollout has the release's libfloor and libfloor-common, which the closure's tcc doesn't
# accept. The bundle carries the newer image's versions as floors, so they move up to them.
consume
floor_moved_status 1.0 > "$work/status"
: > "$work/summary"
reset_requests
ImageVersion=20261108.2 bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log" || { cat "$work/log" >&2; fail 'an older image could not install the floors'; }
installed_at libfloor 1.2 && installed_at libfloor-common 1.2 && installed_at tcc 2.0 || fail 'the floors did not lift the older image'"'"'s packages'
grep -qx "| \`libfloor:$native\` | \`1.2\` | the bundle (the image had 1.0) |" "$work/summary" || fail 'the summary does not show the lifted libfloor'
[ "$(requests apt-cache-requests)" = 0 ] || fail 'a consumer read the package lists'
# What happened on 2026-12-09: a bundle without them (format 2's) can't install there without a download.
consume
for name in libfloor libfloor-common; do
    rm "$work/consumer/apt/${name}_1.2_$native.deb"
    sed -i "/^bundle $name:/d" "$work/consumer/apt/MANIFEST"
done
floor_moved_status 1.0 > "$work/status"
if ImageVersion=20261108.2 bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log"; then fail 'a bundle without the floors installed on an image that lacks them'; fi
grep -q 'do not install on this one (ubuntu26 20261108.2 ' "$work/log" && grep -q 'unmet libfloor (>= 1.2)' "$work/log" || fail 'the bundle without floors failed for another reason'
# A newer image of the rollout, whose libfloor, libfloor-common and zstd are newer than the bundle's, and whose floorer
# needs that libfloor: the bundle accepts them, so they stay, and nothing moves down. Its libpinned and pinner still
# move down to the bundle's, which tcl8.6-dev pins (#2974).
consume
{
    floor_moved_status 1.3 | grep -v -e '^zstd ' -e '^libpinned ' -e '^pinner '
    printf 'floorer %s 1.0 libfloor (>= 1.3)\nzstd %s 1.2\n' "$native" "$native"
    pinned_status 1.1
} > "$work/status"
: > "$work/summary"
reset_requests
ImageVersion=20261108.2 bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log" || { cat "$work/log" >&2; fail 'a newer image could not install the bundle'; }
installed_at libfloor 1.3 && installed_at libfloor-common 1.3 && installed_at zstd 1.2 && installed_at floorer 1.0 || fail 'the bundle moved a newer image'"'"'s packages down'
installed_at libpinned 1.0 && installed_at pinner 1.0 && installed_at tcc 2.0 || fail 'the pinned packages did not move to the bundle'"'"'s versions'
! grep -q -e "libfloor_1.2_$native.deb" -e "zstd_1.1_$native.deb" "$work/apt-requests" || fail 'apt was given what the newer image keeps'
grep -q "::warning title=Offline hosted inputs::libfloor:$native is the runner image's 1.3, newer than the bundle's 1.2, which the bundle accepts: it stays" "$work/log" ||
    fail 'the kept libfloor was not warned about'
grep -qx "| \`zstd:$native\` | \`1.2\` | the runner image (newer than the bundle's 1.1) |" "$work/summary" || fail 'the summary does not show the kept zstd'
grep -qx '3 of the runner image'"'"'s own packages differ from the recorded versions.' "$work/summary" || fail 'the summary does not count the kept packages'
# On the bundle's own image, a package newer than the bundle's is not this image's: it fails.
consume
image_status | sed "s/^zstd $native 1.0$/zstd $native 1.2/" > "$work/status"
if bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log"; then fail 'the bundle'"'"'s own image with a newer zstd was accepted'; fi
grep -q "zstd:$native is installed at 1.2, not at the recorded 1.1" "$work/log" || fail 'the newer zstd was not named'
# What happened on 2026-11-18: a bundle that doesn't carry them (format 1's) can't install there without a download.
consume
for name in libpinned pinner; do
    rm "$work/consumer/apt/${name}_1.0_$native.deb"
    sed -i "/^bundle $name:/d" "$work/consumer/apt/MANIFEST"
done
cp -a "$work/consumer" "$work/uncarried"
moved_status 1.1 > "$work/status"
if ImageVersion=20261108.2 bash "$offline" apt-install "$work/consumer" > /dev/null 2> "$work/log"; then fail 'a bundle without the pinned packages installed on an image that moved them'; fi
grep -q 'do not install on this one (ubuntu26 20261108.2 ' "$work/log" || fail 'the uncarried bundle failed for another reason'
unset GITHUB_STEP_SUMMARY
# On its own image the preparation refuses such a bundle, and acquires the closure again, carrying them.
image_status > "$work/status"
reset_requests
bash "$offline" prepare "$work/uncarried" 2> "$work/log" || { cat "$work/log" >&2; fail 'an uncarried bundle was not repaired'; }
grep -q "input=apt source=network reason=it pins this image's libpinned=1.0 without carrying them" "$work/log" || fail 'the uncarried pin was not the reason'
grep -q "^bundle libpinned:$native 1.0 " "$work/uncarried/apt/MANIFEST" && grep -q "^bundle pinner:$native 1.0 " "$work/uncarried/apt/MANIFEST" || fail 'the repaired bundle does not carry the pinned packages'
# A pinned package that the archive no longer has fails the preparation, naming it: nothing else would carry it.
mv "$work/repository/libpinned_1.0_$native.deb" "$work/libpinned.hidden"
rm -rf "$work/uncarried/apt"
if bash "$offline" prepare "$work/uncarried" 2> "$work/log"; then fail 'a pinned package missing from the archive was not reported'; fi
grep -q 'apt-get download failed 3 times' "$work/log" || fail 'the failed download of the pinned package was not the reason'
mv "$work/libpinned.hidden" "$work/repository/libpinned_1.0_$native.deb"

# #4650: a floor's image version that the archive no longer has (an update superseded it) can't be carried. The
# preparation warns and goes on without it: the bundle installs here, and on images with that version or a newer one.
mv "$work/repository/libfloor_1.2_$native.deb" "$work/libfloor.hidden"
rm -rf "$work/uncarried/apt"
bash "$offline" prepare "$work/uncarried" 2> "$work/log" || { cat "$work/log" >&2; fail 'a superseded floor failed the preparation'; }
grep -q "::warning title=Offline hosted inputs::the closure needs at least this image's libfloor=1.2, above the release's 1.0, and the archive no longer has it" "$work/log" ||
    fail 'the superseded floor was not warned about'
! grep -q -e '^bundle libfloor:' -e '^bundle libfloor-common:' "$work/uncarried/apt/MANIFEST" || fail 'a floor the archive lacks was carried'
mv "$work/libfloor.hidden" "$work/repository/libfloor_1.2_$native.deb"

# A changed package list, release or architecture, or a malformed manifest: the bundle is not this setup's.
check_manifest()
{
    local expression=$1 message=$2
    consume
    sed -i "$expression" "$work/consumer/apt/MANIFEST"
    if bash "$offline" verify "$work/consumer" 2> "$work/log"; then fail "accepted: $message"; fi
}
check_manifest 's/^request gcc /request clang /' 'another package list'
grep -q "its package list is not setup-hosted.sh's" "$work/log" || fail 'the package list was not the reason'
check_manifest "s/^\\(runner [^ ]* [^ ]* \\)[^ ]*/\\1 20.04/" 'another release'
grep -q "not for this runner's release and architecture" "$work/log" || fail 'the release was not the reason'
check_manifest 's/^format .*/format buster-hosted-apt 0/' 'another format'
check_manifest "/^image gcc:/d" 'a package without a version'
grep -q 'records no version of gcc' "$work/log" || fail 'the unrecorded gcc was not the reason'
check_manifest "s/^bundle tcc:$native 2.0 [0-9a-f]*/bundle tcc:$native 2.0 xyz/" 'a malformed digest'
check_manifest '$a bundle tcc:amd64 2.0 0000000000000000000000000000000000000000000000000000000000000000 ../escape.deb' 'a path outside the bundle'
check_manifest 's/^image g++:/image gcc:/' 'a package recorded twice'
grep -q 'records gcc:.* twice' "$work/log" || fail 'the duplicate was not the reason'
check_manifest '$a mirror x' 'an unknown record'
if bash "$offline" verify "$work/absent" 2> /dev/null; then fail 'a missing bundle was accepted'; fi
if bash "$offline" prepare / 2> /dev/null; then fail 'the root directory was prepared'; fi
# A cache miss while the runner can't resolve Ubuntu's archive: the preparation pins it through DNS over HTTPS before
# its network attempts, as setup-hosted.sh did, and leaves the names that resolve alone.
printf 'archive.ubuntu.com\n' > "$work/unresolvable"
reset_requests
ImageVersion=20261115.1 bash "$offline" prepare "$work/rolled" 2> "$work/log" || { cat "$work/log" >&2; fail 'a preparation with an unresolvable archive failed'; }
grep -q 'archive.ubuntu.com does not resolve here; pinned it to 192.0.2.7 through DNS over HTTPS' "$work/log" || fail 'the archive was not pinned'
grep -qx '192.0.2.7 archive.ubuntu.com' "$work/hosts" || fail 'the pin is not in the hosts file'
[ "$(grep -c . "$work/hosts")" = 1 ] || fail 'a name that resolves was pinned'
grep -q 'cloudflare-dns.com/dns-query?name=archive.ubuntu.com&type=A' "$work/curl-requests" || fail 'the pin did not ask Cloudflare'
# The drill's outage (tools/ci/hosts-down.sh) replaces a host's earlier entries, such as those pins, rather than adding
# to them: glibc returns every matching line, so a pin left beside the loopback entry kept the host reachable.
printf '127.0.0.1 localhost\n# pinned\n192.0.2.7 archive.ubuntu.com mirror.example # pin\n198.51.100.1 GitHub.com\n' > "$work/drill-hosts"
BUSTER_HOSTS_FILE="$work/drill-hosts" bash "$root/tools/ci/hosts-down.sh" archive.ubuntu.com github.com || fail 'the drill could not edit its table'
[ "$(cat "$work/drill-hosts")" = "$(printf '127.0.0.1 localhost\n# pinned\n192.0.2.7 mirror.example # pin\n127.0.0.1 archive.ubuntu.com\n::1 archive.ubuntu.com\n127.0.0.1 github.com\n::1 github.com')" ] || { cat "$work/drill-hosts" >&2; fail 'the drill left an earlier address for a host it took down'; }
printf 'hosted-offline: cold (retried) and warm preparation, the consumer'"'"'s offline install and reads, missing files, bad hashes, image and package-list changes, carried exact pins and floors on images that moved them, repairs and DNS-over-HTTPS pins checked\n'
