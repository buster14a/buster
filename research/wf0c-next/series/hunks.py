#!/usr/bin/env python3
"""hunks.py: shows what the rules in hunks.tsv give to each commit."""
from cut import *
s = Series()
for p, k in sorted({(r[0], r[1]) for r in s.rules}):
    s.map[p, k] = {min((r[3] for r in s.rules if (r[0], r[1]) == (p, k)), key=s.ids.index): 'hunks'}
    b, h = dict(cuts(s.base, p)), dict(cuts(s.head, p))
    prev = b[k]
    for c in s.ids:
        t = s.text(p, k, c, b, h)
        if t != prev:
            print('=====', c, p, k)
            print(''.join(l[:140].rstrip('\n') + '\n' for l in list(difflib.unified_diff(prev.splitlines(True), t.splitlines(True), n=0))[2:]))
        prev = t
    assert prev == h[k]
s.save()
