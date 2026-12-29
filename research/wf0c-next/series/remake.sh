#!/usr/bin/env bash
# remake.sh: writes the series again on the branch series-local, which ~/series/final has checked out
D=~/series/final; B=$(python3 -c "import json;print(json.load(open('$(dirname "$0")/series.json'))['base'])")
git -C $D checkout -q -B series-local $B && python3 "$(dirname "$0")/cut.py" commit $D && H=$(python3 -c "import json;print(json.load(open('$(dirname "$0")/series.json'))['head'])") && git -C $D diff --quiet HEAD $H -- . ':!research' && echo "the last tree is the head's"
