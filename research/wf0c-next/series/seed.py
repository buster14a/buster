#!/usr/bin/env python3
"""seed.py: the first map.tsv, from the history. A region that WIP commits of one part of the series touched goes there as it is in the head.
One that several parts touched is replayed in the series' order, commit by commit, with three-way merges: where that is clean, each part gets
its own text (a bridge); where it isn't, the region goes as a whole into the last part. It prints both kinds, since a clean merge isn't a proof.
With a pattern (a regular expression over "path key"), only the regions that match are made again."""
import collections
import re
import sys
from cut import Series, cuts, git, merge3, regions, show

s = Series()
only = sys.argv[1] if len(sys.argv) > 1 else ''
topic = {}
for line in open('wip.txt'):
    if not line.startswith('#'):
        t, *cs = line.split()
        topic.update({c[:7]: t for c in cs})
touched = collections.defaultdict(list)
for n, c in enumerate(git('rev-list', '--no-merges', '--reverse', '--topo-order', f'{s.base}..{s.head}').split()):
    t = topic.get(c[:7])
    fs = [f for f in git('show', '--name-only', '--no-renames', '--format=', c).split('\n') if f and not f.startswith('research/')]
    if t == '-' or not fs:
        continue
    if t is None:
        only or print('NO PART FOR', c[:8], git('log', '-1', '--format=%s', c).strip())
        continue
    for f in fs:
        p, q = dict(regions(show(c + '^', f), f)), dict(regions(show(c, f), f))
        for k in {**p, **q}:
            if p.get(k) != q.get(k):
                touched[f, k].append((s.ids.index(t), n, c, p.get(k, ''), q.get(k, '')))
for r in [r for r in s.map if re.search(only, ' '.join(r))]:
    del s.map[r]
for path, key, how in [u for u in s.unknown() if re.search(only, f'{u[0]} {u[1]}')]:
    ts = sorted(touched.get((path, key), []))
    b, h = dict(cuts(s.base, path)), dict(cuts(s.head, path))
    end = 'gone' if key not in h else 'move' if b.get(key) == h[key] else 'head'
    parts = sorted({t[0] for t in ts})
    if not parts:
        print('BY NO COMMIT', path, key, how)
        continue
    ent = {s.ids[parts[-1]]: end}
    if len(parts) > 1 and end != 'move':
        cur, bad = b.get(key, ''), None
        for i, (t, n, c, p, q) in enumerate(ts):
            if t == parts[-1]:
                break
            if bad is None:
                if cur == p:
                    cur = q
                else:
                    cur, ok = merge3(cur, p, q)
                    bad = None if ok else t
            if ts[i + 1][0] != t and (bad is None or bad == t):
                ent[s.ids[t]] = 'bridge' if cur else 'gone'
                if cur:
                    s.bridge[s.ids[t], path, key] = cur if cur.endswith('\n') else cur + '\n'
        print('several' + (f', CONFLICT AT {s.ids[bad]}' if bad is not None else ''), path, key, *[s.ids[p] for p in parts])
    s.map[path, key] = ent
s.save()
