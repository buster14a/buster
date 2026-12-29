#!/usr/bin/env python3
"""lost.py: lines of the head that neither main nor a WIP commit has, only a merge of main into the head, and that a bridge doesn't have.
A bridge that lacks one may lack a change of main's."""
from cut import *
s = Series()
old = set()
for x in git('rev-list', '--no-merges', f'{s.base}..{s.head}').split():
    old |= {l[1:].strip() for l in git('show', '--format=', '-U0', x, '--', 'src/buster', 'src/tests').split('\n') if l.startswith('+') and not l.startswith('+++')}
for (c, p, k), t in sorted(s.bridge.items()):
    if s.map.get((p, k), {}).get(c) != 'bridge' or not p.endswith(('.c', '.h')) or p.startswith('src/samples'):
        continue
    b, h = dict(cuts(s.base, p)).get(k, ''), dict(cuts(s.head, p)).get(k, '')
    have = {l.strip() for l in (b + t).split('\n')}
    for l in h.split('\n'):
        if l.strip() and l.strip() not in old and l.strip() not in have:
            print(c, p.split('/')[-1], k, '|', l.strip()[:150])
