#!/usr/bin/env python3
"""named.py: what a message names (functions, constants, files, options) that the lines of its commit in the branch series-local don't have, and
whether the tree has it, before or after."""
from cut import *
s = Series()
cs = git('rev-list', '--reverse', f'{s.base}..series-local').split()
for cid, c in zip(s.ids, cs):
    msg = open(f'{HERE}/messages/{cid}.txt').read()
    d = git('show', '--format=', '--stat=300', '-p', c)
    lines = '\n'.join(l for l in d.split('\n') if l[:1] in '+-' or '|' in l or l.startswith('@@'))
    names = set(re.findall(r'\b(?:wf_\w+|Wf\w+|BUSTER_\w+|\w+/[\w./-]+\.\w+|\w+\.(?:c|h|py|txt|ld|layout|order))\b', msg)) | {x for x in re.findall(r'`([^`\s]+)`', msg) if len(x) > 4}
    for n in sorted(names):
        if n not in lines:
            r = subprocess.run(['git', 'grep', '-l', '-F', n, c, '--', 'src', 'docs'], cwd=ROOT, capture_output=True, text=True).stdout.split()
            print(cid, n, '| in the tree:', r[0].split(':', 1)[1] if r else 'NOWHERE')
