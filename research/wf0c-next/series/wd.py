#!/usr/bin/env python3
"""wd.py PATTERN PART...: what the WIP commits of the parts did to the regions that match (PATTERN over "path key")."""
import sys
from cut import *
s = Series()
wip = [l.split() for l in open(f'{HERE}/wip.txt') if not l.startswith('#')]
want = [x[:7] for w in sys.argv[2:] for x in next((l[1:] for l in wip if l[0] == w), [w])]
order = [x for x in git('rev-list', '--reverse', '--topo-order', f'{s.base}..{s.head}').split() if x[:7] in want]
for path, key in [r for r in s.map if re.search(sys.argv[1], ' '.join(r))]:
    for x in order:
        o, n = dict(cuts(x + '^', path)).get(key, ''), dict(cuts(x, path)).get(key, '')
        if o != n:
            print(f'== {x[:8]} {path} {key}')
            print(''.join(list(difflib.unified_diff(o.splitlines(True), n.splitlines(True), n=2))[2:]))
