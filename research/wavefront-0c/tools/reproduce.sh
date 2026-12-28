#!/usr/bin/env bash
# reproduce.sh WORKDIR [ROUNDS] [CPU]: this record's comparison from nothing, in a checkout of this branch. It builds the pinned main and this
# head with the production flags, fetches the pinned inputs, compares every object, and times both cold: one process a corpus, one thread,
# interleaved. CL names CI's clang (23.1.4). With PIN_KIT, the directory of Pin or of Intel SDE's Pin kit, it also counts instructions.
# RAD_HEADERS holds the options for the RAD Debugger's system headers, by default Ubuntu's.
set -euo pipefail
BASE=1c4e6c05de1031a2c9f0b822fff075fa416a6d90
W=$(mkdir -p "${1:?usage: reproduce.sh WORKDIR [ROUNDS] [CPU]}" && cd "$1" && pwd); ROUNDS=${2:-30}; CPU=${3:-1}
export WF_SCRATCH=$W CL=${CL:-clang}
export WF_TREE=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
T=$WF_TREE/research/wavefront-0c/tools
mkdir -p "$W"/{base,out,args,tools}
cp -r "$T"/. "$W/tools/"
for r in base head; do
  rev=$BASE; [ $r = head ] && rev=HEAD
  rm -rf "$W/src.$r"; mkdir "$W/src.$r"; git -C "$WF_TREE" archive "$rev" src build.sh cmake CMakeLists.txt CMakePresets.json | tar -x -C "$W/src.$r"
done
"$T/mkcc.sh" "$W/src.base" "$W/base/buster-cc"; "$T/mkcc.sh" "$W/src.head" "$W/out/buster-cc"
"$CL" -O2 -o "$W/fetch-pinned" "$WF_TREE/src/buster/tools/ci/fetch-pinned.c"
[ -d "$W/inputs" ] || "$W/fetch-pinned" wavefront "$W/inputs"
mkdir -p "$W/inputs/raddebugger/build"
N=$("$CL" -dumpversion | cut -d. -f1)
read -ra H <<< "${RAD_HEADERS:-$(pkg-config --cflags freetype2) -isystem /usr/lib/clang/$N/include -isystem /usr/include/x86_64-linux-gnu -isystem /usr/include}"
python3 -I "$T/mkargs.py" "$W/inputs" "$W/args" "${H[@]}"
"$CL" -O2 -o "$W/tools/xcold" "$T/xcold.c" -lm
echo "== objects, byte for byte"
python3 -I "$T/objcmp.py" "$W/out/buster-cc" ctest220 lua33 musl1336 sqlite3 shell raddbg radbin lnk
echo "== cold wall time, pinned main and head, ratio with its 95% interval"
for c in ctest220 lua33 musl1336 sqlite3 shell raddbg radbin lnk; do "$W/tools/xcold" "$W/args" $c /dev/shm/xc "$ROUNDS" "$CPU" batch "$W/base/buster-cc" "$W/out/buster-cc"; done
if [ -n "${PIN_KIT:-}" ]; then
  echo "== instructions, by the software PMU"
  make -s -C "$W/tools/pmu" PIN_ROOT="$PIN_KIT" >/dev/null
  mkdir -p "$W/pmu"; cp -r "$W/tools/pmu/." "$W/pmu/"; mkdir -p "$W/sde/kit"; ln -sfn "$PIN_KIT" "$W/sde/kit/pinkit"
  python3 -I "$T/shortargs.py"
  "$T/pm.sh" "$W/base/buster-cc" base ctest220 lua33 musl1336 sqlite3 shell raddbg radbin lnk > /dev/null
  "$T/pm.sh" "$W/out/buster-cc" head ctest220 lua33 musl1336 sqlite3 shell raddbg radbin lnk
fi
