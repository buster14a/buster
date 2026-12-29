#!/usr/bin/env bash
# syn.sh ID...: build the trees from the map and check the syntax of all four drivers
export CL=$(ls -d ~/.cache/buster/toolchain/*/llvm-*/bin/clang | head -1)
C=/home/user/buster/research/wf0c-next/series/cut.py
one() { i=$1; T=~/series/$i; [ -n "$NOBUILD" ] || python3 $C build $i $T; cd $T; mapfile -d '' -t H < ~/series/hostflags
 for n in ${N:-cc wf opt cxx}; do case $n in cc) s=src/buster/app/cc.c;; wf) s=src/tests/compiler/driver.c;; opt) s=src/buster/app/opt.c;; cxx) s=src/buster/app/cxx.c;; esac
 F=$(sed -n "s/^buster-$n compile //p" src/buster/app/drivers.flags); timeout 100 $CL "${H[@]}" ${F//-mllvm -fs-profile-file=*cc.layout/} -ferror-limit=0 -fsyntax-only -Isrc $s > ~/series/$i.$n.syn 2>&1; echo "$i $n $(grep -c 'error:' ~/series/$i.$n.syn)"; done; }
for i in "$@"; do one $i & while [ $(jobs -rp | wc -l) -ge 4 ]; do wait -n; done; done; wait
