#!/usr/bin/env python3
"""back.py: lines that a commit of the series adds or takes out, that a later one undoes, and that the head has as the first left them."""
from cut import *
s = Series()
for (p, k), ent in sorted(s.map.items()):
    if not p.endswith(('.c', '.h', '.txt', '.md')):
        continue
    b, h = dict(cuts(s.base, p)), dict(cuts(s.head, p))
    cs = sorted(ent, key=s.ids.index)
    ts = [collections.Counter(l.strip() for l in (t or '').split('\n') if l.strip()) for t in [b.get(k)] + [s.text(p, k, c, b, h) for c in cs]]
    for l in set().union(*ts):
        n = [t[l] for t in ts]
        for i in range(1, len(n) - 1):
            if n[i] != n[i - 1] and n[i + 1] != n[i] and n[-1] == n[i] and (n[i] - n[i - 1]) * (n[i + 1] - n[i]) < 0:
                print(cs[i - 1], '->', cs[i], p.split('/')[-1], k, n, '|', l[:140])
                break
