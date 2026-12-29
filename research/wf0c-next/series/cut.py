#!/usr/bin/env python3
"""cut.py COMMAND: cuts the difference between a base and a head into a series of commits, by a map from regions to commits.

A region is a function, a table, a declaration, a preprocessor line or a member of a large structure (chunks.py); any file that isn't C is
one region. map.tsv says for each region that differs between base and head from which commit on it has which text: `head`, `gone`, `move`
(the same text at the head's place), `hunks` (its lines are divided by the rules in hunks.tsv) or `bridge`, a text of its own in bridges/COMMIT/FILE, for a state that neither base nor head has.

  build ID DIR     write the tree of commit ID to DIR, a worktree of the base (only files that change are touched)
  absorb ID DIR [THEN]  take what was edited in DIR since build into bridges for ID (or `head`, where the text is the head's); THEN is the
                   commit that has the head's text of a region which had it at ID until now
  set ID PATTERN   put all regions that match PATTERN (a regular expression over "path key") into commit ID, as in the head
  drop ID PATTERN  take ID out of the entries of the regions that match
  graft ID PATTERN COMMIT...  give the matching regions, as bridges for ID, what the WIP commits did to them
  ungraft ID PATTERN COMMIT...  the head's text without what the WIP commits did (a part's name stands for all of its commits)
  check            compare the map with base and head: regions that it doesn't know, and entries that no longer change anything
  rebase HEAD      go to a newer head: each new commit's change goes to the part that wip.txt gives it (COMMIT, or COMMIT:PATTERN for some of its
                   regions, over "path_key"), and into the bridges behind that. Lists what has no part, and what doesn't merge
  newbase MAIN     go to a newer main, which the head has: do it with the rebase to the head that merged it
  list [ID]        regions by commit
  commit DIR       write all commits of the series on a branch in the worktree DIR
"""
import collections
import difflib
import json
import os
import re
import subprocess
import sys
import tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from chunks import cut

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = subprocess.run(['git', '-C', HERE, 'rev-parse', '--show-toplevel'], capture_output=True, text=True).stdout.strip()
ENC = dict(encoding='utf-8', errors='surrogateescape', newline='')
_show, _cut = {}, {}


def git(*a, cwd=ROOT, check=True, text=True, stdin=None):
    r = subprocess.run(['git', *a], cwd=cwd, capture_output=True, input=stdin)
    if check and r.returncode:
        sys.exit(f"git {' '.join(a[:4])}: {r.stderr.decode()}")
    return r.stdout.decode('utf-8', 'surrogateescape') if text else r.stdout


def show(rev, path):
    """A file's text, or None."""
    if (rev, path) not in _show:
        r = subprocess.run(['git', 'show', f'{rev}:{path}'], cwd=ROOT, capture_output=True)
        _show[rev, path] = r.stdout.decode('utf-8', 'surrogateescape') if r.returncode == 0 else None
    return _show[rev, path]


def regions(text, path):
    if text is None:
        return []
    return cut(text) if path.endswith(('.c', '.h')) and not path.startswith('src/samples/') else [('file', text)]


def cuts(rev, path):
    if (rev, path) not in _cut:
        _cut[rev, path] = regions(show(rev, path), path)
    return _cut[rev, path]


def merge3(cur, old, new):
    """(text, clean)"""
    fs = []
    for t in (cur, old, new):
        f = tempfile.NamedTemporaryFile('w', delete=False, **ENC)
        f.write(t if t.endswith('\n') or not t else t + '\n')
        f.close()
        fs.append(f.name)
    r = subprocess.run(['git', 'merge-file', '-p', '--diff3', *fs], capture_output=True)
    for f in fs:
        os.unlink(f)
    out, clean = r.stdout.decode('utf-8', 'surrogateescape'), True
    if r.returncode:
        # Where one side has the other's text in it, that side is the answer.
        def pick(m):
            nonlocal clean
            ours, theirs = m.group(1), m.group(3)
            if m.group(2) == '' and theirs in ours:
                return ours
            if m.group(2) == '' and ours in theirs:
                return theirs
            clean = False
            return m.group(0)
        out = re.sub(r'<<<<<<< [^\n]*\n(.*?)\|\|\|\|\|\|\| [^\n]*\n(.*?)=======\n(.*?)>>>>>>> [^\n]*\n', pick, out, flags=re.S)
    return out, clean


class Series:
    def __init__(self):
        cfg = json.load(open(f'{HERE}/series.json'))
        self.base, self.head, self.ids = cfg['base'], cfg['head'], [c[0] for c in cfg['commits']]
        self.titles = dict(cfg['commits'])
        self.cfg = cfg
        self.map = {}
        self.bridge = {}
        self.rules = [l.rstrip('\n').split('\t') for l in open(f'{HERE}/hunks.tsv', **ENC) if l.strip() and not l.startswith('#')] if os.path.exists(f'{HERE}/hunks.tsv') else []
        if os.path.exists(f'{HERE}/map.tsv'):
            for line in open(f'{HERE}/map.tsv', **ENC):
                if line.strip() and not line.startswith('#'):
                    path, key, ent = line.rstrip('\n').split('\t')
                    self.map[path, key] = {e.split('=')[0]: e.split('=')[1] for e in ent.split()}
        for d, _, fs in os.walk(f'{HERE}/bridges'):
            for f in fs:
                cid = os.path.relpath(d, f'{HERE}/bridges')
                path = f[:-7].replace('+', '/')
                key, buf = None, []
                for line in open(f'{d}/{f}', **ENC).read().splitlines(True) + ['@@@@ \n']:
                    if line.startswith('@@@@ '):
                        if key:
                            self.bridge[cid, path, key] = ''.join(buf)
                        key, buf = line[5:].rstrip('\n'), []
                    else:
                        buf.append(line)

    def save(self):
        json.dump(self.cfg, open(f'{HERE}/series.json', 'w'), indent=1)
        with open(f'{HERE}/map.tsv', 'w', **ENC) as f:
            f.write('# path\tregion\tCOMMIT=text from there on\n')
            for (path, key), ent in sorted(self.map.items()):
                ent = sorted(ent.items(), key=lambda e: self.ids.index(e[0]))
                f.write(f'{path}\t{key}\t' + ' '.join(f'{a}={b}' for a, b in ent) + '\n')
        used = {(c, p, k) for (p, k), ent in self.map.items() for c, v in ent.items() if v == 'bridge'}
        out = collections.defaultdict(list)
        for (c, p, k), t in sorted(self.bridge.items()):
            if (c, p, k) in used:
                assert t.endswith('\n') and '\n@@@@ ' not in t, (c, p, k)
                out[c, p].append(f'@@@@ {k}\n{t}')
        subprocess.run(['rm', '-rf', f'{HERE}/bridges'])
        for (c, p), ts in out.items():
            os.makedirs(f'{HERE}/bridges/{c}', exist_ok=True)
            open(f"{HERE}/bridges/{c}/{p.replace('/', '+')}.bridge", 'w', **ENC).write(''.join(ts))

    def files(self):
        fs = git('diff', '--name-only', '--no-renames', self.base, self.head).split('\n')
        return [f for f in fs if f and not f.startswith('research/')]

    def entry(self, path, key, cid):
        """(version, its commit) that holds at commit cid, or (None, None) for the base's."""
        ent, i = self.map.get((path, key), {}), self.ids.index(cid)
        best = max((self.ids.index(c) for c in ent if self.ids.index(c) <= i), default=-1)
        return (ent[self.ids[best]], self.ids[best]) if best >= 0 else (None, None)

    def text(self, path, key, cid, b, h):
        v, c = self.entry(path, key, cid)
        if v == 'hunks':
            return self.by_hunks(path, key, cid, b.get(key) or '', h.get(key) or '')
        return b.get(key) if v is None else h[key] if v == 'head' else b[key] if v == 'move' else None if v == 'gone' else self.bridge[c, path, key]

    def by_hunks(self, path, key, cid, old, new):
        """The region with the hunks of the commits up to cid. A line that comes in goes to the commit of the rule of hunks.tsv
        that matches it, or stays with the line before it."""
        rules = [(re.compile(r[2]), r[3]) for r in self.rules if r[0] == path and r[1] == key]
        rest = rules.pop()[1]
        i, out = self.ids.index(cid), []
        a, b = old.splitlines(True), new.splitlines(True)
        for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
            if op == 'equal':
                out += a[i1:i2]
                continue
            # What is taken out goes with the first piece of what comes in.
            now = next((r[1] for l in b[j1:j1 + 1] or a[i1:i2] for r in rules if r[0].search(l)), None)
            first = now or next((r[1] for l in a[i1:i2] + b[j1:j2] for r in rules if r[0].search(l)), rest)
            now = first
            if self.ids.index(first) > i:
                out += a[i1:i2]
            for l in b[j1:j2]:
                now = next((r[1] for r in rules if r[0].search(l)), now)
                out += [l] if self.ids.index(now) <= i else []
        return ''.join(out)

    def order(self, path):
        """[(key, where)]: where is 'both', or 'base' or 'head' for a region that only one of them has there."""
        bk, hk = [k for k, _ in cuts(self.base, path)], [k for k, _ in cuts(self.head, path)]
        out = []
        for op, i1, i2, j1, j2 in difflib.SequenceMatcher(None, bk, hk, autojunk=False).get_opcodes():
            if op == 'equal':
                out += [(k, 'both') for k in bk[i1:i2]]
            else:
                out += [(k, 'base') for k in bk[i1:i2]] + [(k, 'head') for k in hk[j1:j2]]
        return out

    def file_at(self, path, cid):
        b, h = dict(cuts(self.base, path)), dict(cuts(self.head, path))
        parts = []
        for key, where in self.order(path):
            v, _ = self.entry(path, key, cid)
            if key in b and key in h and where != 'both' and (where == 'head') != (v is not None):
                continue
            t = self.text(path, key, cid, b, h)
            if t is not None:
                parts.append(t)
        return ''.join(parts) if parts else None

    def unknown(self):
        out = []
        for path in self.files():
            b, h = dict(cuts(self.base, path)), dict(cuts(self.head, path))
            moved = {k for k, w in self.order(path) if w != 'both' and k in b and k in h}
            for k in list(h) + [k for k in b if k not in h]:
                if (b.get(k) != h.get(k) or k in moved) and (path, k) not in self.map:
                    out.append((path, k, 'moved' if b.get(k) == h.get(k) else 'new' if k not in b else 'gone' if k not in h else 'changed'))
        return out

    def last_is_head(self):
        bad = []
        for (path, key), ent in self.map.items():
            b, h = dict(cuts(self.base, path)), dict(cuts(self.head, path))
            if self.text(path, key, self.ids[-1], b, h) != h.get(key):
                bad.append((path, key))
        return bad


def write(path, text, d):
    p = f'{d}/{path}'
    if text is None:
        if os.path.exists(p):
            os.unlink(p)
        return
    os.makedirs(os.path.dirname(p), exist_ok=True)
    data = text.encode('utf-8', 'surrogateescape')
    if not os.path.exists(p) or open(p, 'rb').read() != data:
        open(p, 'wb').write(data)


def absorb(s, cid, d, then=None):
    for path in s.files():
        p = f'{d}/{path}'
        now = open(p, 'rb').read().decode('utf-8', 'surrogateescape') if os.path.exists(p) else None
        if now == s.file_at(path, cid):
            continue
        b, h, n, last = dict(cuts(s.base, path)), dict(cuts(s.head, path)), {}, None
        for k, t in regions(now, path):
            if k in b or k in h or last is None:
                n[k], last = t, k
            else:
                n[last] += t  # a region that only a bridge has belongs to the one in front of it
        for k in list(n) + [k for k in list(b) + list(h) if k not in n]:
            old = s.text(path, k, cid, b, h) if k in b or k in h else None
            if n.get(k) == old:
                continue
            if k not in b and k not in h:
                print('NOT TAKEN, neither base nor head has this region:', path, k)
                continue
            ent = s.map.setdefault((path, k), {})
            if n.get(k) != h.get(k) and (not ent or max(s.ids.index(c) for c in ent) <= s.ids.index(cid)):
                if then is None:
                    print('SAY WHERE THE HEAD\'S TEXT COMES (absorb ID DIR THEN):', path, k)
                    continue
                ent[then] = 'head' if k in h else 'gone'
            # The bridges behind this commit get the change, too.
            for c in sorted((c for c, v in ent.items() if v == 'bridge' and s.ids.index(c) > s.ids.index(cid)), key=s.ids.index):
                t, clean = merge3(s.bridge[c, path, k], old or '', n.get(k, ''))
                s.bridge[c, path, k] = t
                print('  bridge at', c, 'merged' if clean else 'CONFLICT, edit it', path, k)
            if k in n and n[k] == h.get(k):
                ent[cid] = 'head'
            elif k not in n:
                ent[cid] = 'gone'
            elif n[k] == b.get(k) and s.entry(path, k, cid)[1] == cid:
                del ent[cid]
            else:
                ent[cid] = 'bridge'
                s.bridge[cid, path, k] = n[k] if n[k].endswith('\n') else n[k] + '\n'
            if (path, k) in s.map and not s.map[path, k]:
                del s.map[path, k]
            print(f'{cid}: {path} {k}: {ent.get(cid, "base")}')
        if s.file_at(path, cid) != now:
            print('DIFFERS STILL (order of regions?):', path)
    s.save()


def tidy(s):
    """Leaves out entries that change nothing."""
    n = 0
    for (path, key), ent in list(s.map.items()):
        b, h = dict(cuts(s.base, path)), dict(cuts(s.head, path))
        cur = b.get(key)
        if 'hunks' in ent.values():
            continue
        for c in sorted(ent, key=s.ids.index):
            t = s.text(path, key, c, b, h)
            if t == cur and ent[c] != 'move' and not (cur == b.get(key) and key in b and key in h and b[key] == h[key]):
                del ent[c]
                n += 1
            cur = t
        for c in sorted(ent, key=s.ids.index):
            if ent[c] == 'bridge' and s.bridge[c, path, key] == h.get(key):
                ent[c] = 'head'
        if not ent:
            del s.map[path, key]
    return n


def main():
    c, a = (sys.argv[1] if len(sys.argv) > 1 else 'help'), sys.argv[2:]
    if c == 'help':
        print(__doc__)
        return
    s = Series()
    if c == 'build':
        for path in s.files():
            write(path, s.file_at(path, a[0]), a[1])
    elif c == 'absorb':
        absorb(s, *a)
    elif c == 'set':
        n = 0
        for (path, key) in list(s.map) + [(p, k) for p, k, _ in s.unknown()]:
            if re.search(a[1], f'{path} {key}'):
                h, b = dict(cuts(s.head, path)), dict(cuts(s.base, path))
                s.map[path, key] = {a[0]: 'gone' if key not in h else 'move' if b.get(key) == h[key] else 'head'}
                n += 1
                print(path, key)
        s.save()
        print(n)
    elif c == 'drop':
        for r in [r for r in s.map if re.search(a[1], ' '.join(r)) and a[0] in s.map[r]]:
            print(*r, s.map[r].pop(a[0]))
            if not s.map[r]:
                del s.map[r]
        s.save()
    elif c in ('graft', 'ungraft'):
        wip = [l.split() for l in open(f'{HERE}/wip.txt') if not l.startswith('#')]
        want = [x[:7] for w in a[2:] for x in next((l[1:] for l in wip if l[0] == w), [w])]
        order = [x for x in git('rev-list', '--reverse', '--topo-order', f'{s.base}..{s.head}').split() if x[:7] in want]
        for path, key in [r for r in s.map if re.search(a[1], ' '.join(r))]:
            b, h = dict(cuts(s.base, path)), dict(cuts(s.head, path))
            cur, clean = (h.get(key, '') if c == 'ungraft' else s.text(path, key, a[0], b, h) or ''), True
            for x in order if c == 'graft' else order[::-1]:
                o, n = dict(cuts(x + '^', path)).get(key, ''), dict(cuts(x, path)).get(key, '')
                if o != n:
                    cur, ok = merge3(cur, o, n) if c == 'graft' else merge3(cur, n, o)
                    clean &= ok
                    print('  ', x[:8], 'clean' if ok else 'CONFLICT')
            s.map[path, key][a[0]] = 'bridge'
            s.bridge[a[0], path, key] = cur
            print('grafted' if clean else 'CONFLICT, edit it', path, key)
        s.save()
    elif c in ('check', 'tidy'):
        if c == 'tidy':
            print('tidied', tidy(s))
            s.save()
        u, bad = s.unknown(), s.last_is_head()
        for x in u:
            print('UNKNOWN', *x)
        for x in bad:
            print('NOT THE HEAD AT THE END', *x)
        wrong = [p for p in s.files() if s.file_at(p, s.ids[-1]) != show(s.head, p)]
        for x in wrong:
            print('FILE DIFFERS AT THE END', x)
        print(f'{len(u)} unknown, {len(bad) + len(wrong)} wrong, {len(s.map)} regions, {len(s.bridge)} bridges')
        sys.exit(bool(u or bad or wrong))
    elif c == 'rebase':
        # Each new commit's change goes to its part (wip.txt): to the text of that part and of all behind it that have one of their own.
        old, new = s.head, git('rev-parse', a[0]).strip()
        parts = [l.split() for l in open(f'{HERE}/wip.txt') if l.strip() and not l.startswith('#')]
        fail = 0
        for x in git('rev-list', '--no-merges', '--reverse', '--topo-order', f'{old}..{new}', f'^{s.base}').split():
            fs = [f for f in git('show', '--name-only', '--no-renames', '--format=', x).split('\n') if f and not f.startswith('research/')]
            if fs and not any(w.split(':')[0][:7] == x[:7] for p in parts for w in p[1:]):
                print('NO PART in wip.txt FOR', x[:8], git('log', '-1', '--format=%s', x).strip())
                fail += 1
                continue
            for path in fs:
                o, n = dict(cuts(x + '^', path)), dict(cuts(x, path))
                for key in [k for k in {**o, **n} if o.get(k) != n.get(k)]:
                    hit = [p[0] for p in parts for w in p[1:] if w[:7] == x[:7] and ':' in w and re.search(w.split(':', 1)[1], f'{path}_{key}')]
                    part = (hit or [p[0] for p in parts for w in p[1:] if w[:7] == x[:7] and ':' not in w] or [None])[0]
                    if part is None:
                        print('NO PART in wip.txt FOR', x[:8], path, key)
                        fail += 1
                        continue
                    ent, at = s.map.setdefault((path, key), {}), s.ids.index(part)
                    if 'hunks' in ent.values():
                        print('by hunks.tsv, look at hunks.py:', path, key)
                        continue
                    if ent and max(s.ids.index(c) for c in ent) < at:
                        last = max(ent, key=s.ids.index)
                        if ent[last] == 'head':
                            t = dict(cuts(old, path)).get(key)
                            ent[last] = 'bridge'
                            s.bridge[last, path, key] = t
                        ent[part] = 'head'
                        print('new entry', part, path, key)
                    elif not ent:
                        ent[part] = 'head'
                        print('new region', part, path, key)
                    elif part not in ent and any(v == 'bridge' or v == 'head' for v in ent.values()):
                        before = [c for c in ent if s.ids.index(c) < at]
                        if before:
                            first = max(before, key=s.ids.index)
                            if ent[first] == 'bridge':
                                ent[part] = 'bridge'
                                s.bridge[part, path, key] = s.bridge[first, path, key]
                        else:
                            ent[part] = 'bridge'
                            s.bridge[part, path, key] = dict(cuts(s.base, path)).get(key, '')
                    for c2 in [c2 for c2, v in ent.items() if v == 'bridge' and s.ids.index(c2) >= at]:
                        t, clean = merge3(s.bridge[c2, path, key], o.get(key, ''), n.get(key, ''))
                        s.bridge[c2, path, key] = t
                        print('  bridge', 'merged' if clean else 'CONFLICT, edit it', c2, path, key)
                        fail += not clean
        s.cfg['head'] = s.head = new
        for (path, key), ent in list(s.map.items()):
            last = max(ent, key=s.ids.index)
            b, h = dict(cuts(s.base, path)), dict(cuts(new, path))
            if ent[last] in ('head', 'gone', 'move'):
                ent[last] = 'gone' if key not in h else 'move' if b.get(key) == h[key] else 'head'
            for c2, v in list(ent.items()):
                if v == 'head' and key not in h:
                    ent[c2] = 'gone'
            if key not in b and key not in h:
                del s.map[path, key]
        s.save()
        s = Series()
        u = s.unknown()
        for x in u:
            print('UNKNOWN', *x)
        print(f'{len(u)} unknown, {fail} conflicts or commits without a part')
        sys.exit(bool(u or fail))
    elif c == 'newbase':
        # Another main: the bridges get what it changed in their regions, and what the map says of regions that are alike now goes.
        old, new = s.base, git('rev-parse', a[0]).strip()
        fail = 0
        for (cid, path, key), t in list(s.bridge.items()):
            if s.map.get((path, key), {}).get(cid) != 'bridge':
                continue
            o, n = dict(cuts(old, path)).get(key, ''), dict(cuts(new, path)).get(key, '')
            if o != n:
                r, clean = merge3(t, o, n)
                print('bridge', 'merged' if clean else 'CONFLICT, edit it', cid, path, key)
                s.bridge[cid, path, key] = r
                fail += not clean
        s.cfg['base'] = s.base = new
        for (path, key), ent in list(s.map.items()):
            b, h = dict(cuts(new, path)), dict(cuts(s.head, path))
            if b.get(key) == h.get(key) and key not in {k for k, w in s.order(path) if w != 'both'}:
                print('like the new base now', path, key, *ent)
                del s.map[path, key]
        s.save()
        s = Series()
        u = s.unknown()
        for x in u:
            print('UNKNOWN', *x)
        print(f'{len(u)} unknown, {fail} conflicts')
    elif c == 'list':
        by = collections.defaultdict(list)
        for (path, key), ent in s.map.items():
            for x, v in ent.items():
                by[x].append((path, key, v))
        for x in s.ids if not a else a:
            print(f'== {x} {s.titles[x]}: {len(by[x])} regions, {sum(v == "bridge" for _, _, v in by[x])} bridges')
            if a:
                for r in by[x]:
                    print('  ', *r)
    elif c == 'commit':
        d = a[0]
        trailers = open(f'{HERE}/trailers.txt').read()
        for x in s.ids:
            for path in s.files():
                write(path, s.file_at(path, x), d)
            git('add', '-A', '--', *[p for p in s.files() if os.path.exists(f'{d}/{p}') or git('ls-files', '--', p, cwd=d).strip()], cwd=d)
            msg = f'{HERE}/messages/{x}.txt'
            git('commit', '-q', '-F', '-', cwd=d, stdin=(open(msg).read().rstrip('\n') + '\n\n' + trailers).encode())
            print(git('log', '-1', '--format=%h %s', cwd=d).strip())
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
