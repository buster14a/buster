#!/usr/bin/env bash
# setup.sh DIR: everything to compare two builds of buster-cc in a Linux container with AVX-512, from nothing, in about three minutes: CI's
# toolchain, the pinned corpora and their argument lists, Intel Pin with the counting tools, and base B (main with #6826 and one fix) built as
# DIR/bin/B. Run it from a checkout of buster. Then: export WF0C=DIR; "$WF0C"/run.sh help
set -eu
mkdir -p "$1"; D=$(cd "$1" && pwd); R=$(git rev-parse --show-toplevel); T=$(cd "$(dirname "$0")" && pwd); export WF0C=$D
(apt-get install -y zstd pkg-config libfreetype-dev libx11-dev libxext-dev libxfixes-dev libxrandr-dev libxcursor-dev libxi-dev mesa-common-dev libgl-dev libegl-dev strace linux-tools-generic || true) > "$D/apt.log" 2>&1
(cd "$R" && ./build.sh print-host-flags > /dev/null 2> "$D/toolchain.log")
cc -O2 -o "$D/fetch-pinned" "$R/src/buster/tools/ci/fetch-pinned.c"
[ -d "$D/inputs" ] || "$D/fetch-pinned" wavefront "$D/inputs" > "$D/fetch.log" 2>&1
mkdir -p "$D/inputs/raddebugger/build" "$D/out" "$D/bin" "$D/sde"
N=$(ls /usr/lib/clang | grep -E '^[0-9]+$' | sort -n | tail -1)
python3 -I "$T/mkargs.py" "$D/inputs" "$D/args" $(pkg-config --cflags freetype2) -isystem "/usr/lib/clang/$N/include" -isystem /usr/include/x86_64-linux-gnu -isystem /usr/include
if [ ! -d "$D/sde/pinkit" ]; then curl -sS -o "$D/sde.tar.xz" https://downloadmirror.intel.com/859732/sde-external-9.58.0-2025-06-16-lin.tar.xz; tar -xJf "$D/sde.tar.xz" -C "$D/sde" --strip-components=1; rm "$D/sde.tar.xz"; fi
cp -r "$T/pin" "$D/"; make -s -C "$D/pin" PIN_ROOT="$D/sde/pinkit" > "$D/pin.log" 2>&1; ls "$D/pin/obj-intel64/pmu.so"
cc -O2 -o "$D/nothp" "$T/nothp.c"; cc -O2 -static -w -o "$D/cold" "$T/cold.c"
ln -sfn "$T/run.sh" "$D/run.sh"; ln -sfn "$T" "$D/tools"; [ -d "$D/tree.B" ] || { git -C "$R" fetch -q origin claude/ecstatic-newton-c7koz0-fixes 2> /dev/null || true; git -C "$R" worktree add -q --detach "$D/tree.B" b376142cdb7bb70342ae96e25be132e55cfb1c48; }
"$T/build.sh" "$D/tree.B" "$D/bin/B"; for c in sqlite3 shell radbin lnk raddbg ctest220 lua33; do "$T/run.sh" count B $c > /dev/null & done; wait; echo "ready: export WF0C=$D WF_SCRATCH=$D"
