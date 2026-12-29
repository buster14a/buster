#!/usr/bin/env python3
"""own.py: lines that a WIP commit adds to a region and that the head's region still has, but that the region doesn't have at the commit of the
series which that WIP commit belongs to (wip.txt)."""
from cut import *
s = Series()
parts = [l.split() for l in open(f'{HERE}/wip.txt') if l.strip() and not l.startswith('#')]
for x in git('rev-list', '--no-merges', '--reverse', '--topo-order', f'{s.base}..{s.head}').split():
    for path in [f for f in git('show', '--name-only', '--no-renames', '--format=', x).split('\n') if f and not f.startswith('research/') and f in s.files()]:
        o, n = dict(cuts(x + '^', path)), dict(cuts(x, path))
        b, h = dict(cuts(s.base, path)), dict(cuts(s.head, path))
        for key in [k for k in n if o.get(k) != n[k] and k in h]:
            if 'hunks' in s.map.get((path, key), {}).values():
                continue
            hit = [p[0] for p in parts for w in p[1:] if w[:7] == x[:7] and ':' in w and re.search(w.split(':', 1)[1], f'{path}_{key}')]
            part = (hit or [p[0] for p in parts for w in p[1:] if w[:7] == x[:7] and ':' not in w] or ['-'])[0]
            if part == '-':
                continue
            had = {l.strip() for l in (o.get(key) or '').split('\n')}
            now = {l.strip() for l in (s.text(path, key, part, b, h) or '').split('\n')}
            end = {l.strip() for l in h[key].split('\n')}
            lost = [l.strip() for l in n[key].split('\n') if len(l.strip()) > 1 and l.strip() not in had and l.strip() in end and l.strip() not in now]
            if lost:
                print(f'{part} {x[:8]} {path.split("/")[-1]} {key} {s.map.get((path, key))}: {len(lost)} lines, {lost[0][:90]}')
