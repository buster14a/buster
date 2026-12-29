#!/usr/bin/env bash
# policy.sh ID...: what CI's policy job says of a state's source
Q=~/series/q; mkdir -p $Q; S=/home/user/buster/src/buster/tools/ci
for t in single_return style inventory guide-size; do [ -x $Q/$t ] || (cd /home/user/buster; clang -std=c17 -O2 -w -fno-strict-aliasing $([ $t = modules ] && echo "$(cat ~/series/modflags 2>/dev/null)") -o $Q/$t $S/$t.c -Isrc) || cc -std=c17 -O2 -w -fno-strict-aliasing -o $Q/$t $S/$t.c; done
for i in "$@"; do cd ~/series/$i; git add -A >/dev/null; r=""
 git ls-files -z -- 'src/*.[ch]' ':!src/samples' ':!src/tests/tools/ci' | $Q/single_return check > $Q/$i.sr 2>&1; r="$r single_return=$?"
 git ls-files -z | $Q/style check src/buster/tools/ci/style-allowed.txt > $Q/$i.st 2>&1; r="$r style=$?"; $Q/inventory check > $Q/$i.iv 2>&1; r="$r inventory=$?"; $Q/guide-size check > $Q/$i.gs 2>&1; r="$r guide=$?"
 $Q/modules check --area base --builds src/buster/tools/ci/modules-builds.txt > $Q/$i.mo 2>&1; r="$r modules=$? ($(tail -1 $Q/$i.mo | cut -c1-100))"; git reset -q; echo "$i:$r"; done
