#!/usr/bin/env python3
"""sizes.py: files, added and removed lines of each commit of the series, by git's own diff of the built trees."""
import sys
import tempfile
from cut import *
s = Series()
prev = {p: show(s.base, p) for p in s.files()}
for c in s.ids:
    add = rem = 0
    files = []
    for p in s.files():
        t = s.file_at(p, c)
        if t != prev[p]:
            with tempfile.NamedTemporaryFile('w', **ENC) as a, tempfile.NamedTemporaryFile('w', **ENC) as b:
                a.write(prev[p] or ''); a.flush(); b.write(t or ''); b.flush()
                n = git('diff', '--no-index', '--numstat', a.name, b.name, check=False).split()
            x, y = (0, 0) if n[0] == '-' else (int(n[0]), int(n[1]))
            add, rem = add + x, rem + y
            files.append(f"{p.split('/')[-1]} +{x} -{y}")
            prev[p] = t
    print(f'{c:5} {len(files):3} files +{add} -{rem}: {", ".join(files)}')
