# classify.py BASE NEW DIR...: sorts every program that mfuzz runs saved as different in their directories /dev/shm/mfuzz.PID. If both builds take all of its files, each file is
# expanded by clang -E, too, and the first token that differs in a line is looked up there, and in gcc's if clang
# has BASE's (clang counts a name behind a splice to the line in front of it, gcc and BASE don't). If not, the first messages that differ are
# given. "undecided" are the lines where clang has neither build's token, or both.
import collections, os, re, subprocess, sys
base, new = (os.path.realpath(x) for x in sys.argv[1:3])
kinds = collections.defaultdict(list)

def run(b, files, d):
    r = subprocess.run([b, '-c'] + files, cwd=d, capture_output=True)
    return r.returncode, r.stdout, r.stderr

def plain(t):
    # Without places. How a character constant is numbered depends on what stands around it, and clang -E has moved that.
    return re.sub(rb"\b\d+:(?=')", b'', re.sub(rb'\s+', b' ', re.sub(rb'@\d+', b'', t))).strip().split(b' ')

def verdict(x, y, lines):
    """Who has the first token that differs as clang does, in the lines of clang's that begin alike? '' if clang has neither or both."""
    i = next((i for i, (p, q) in enumerate(zip(x, y)) if p != q), min(len(x), len(y)))
    said = set(b''.join(l[i:i + 1]) for l in lines if l[:i] == y[:i])
    a, b = b''.join(x[i:i + 1]) in said, b''.join(y[i:i + 1]) in said
    return 'base' if a and not b else 'new' if b and not a else ''

def expanded(cc, f, d):
    try:
        r = subprocess.run([cc, '-w', '-E', '-P', f] + (['-ferror-limit=0'] if cc == 'clang' else []), cwd=d, capture_output=True, timeout=4)
    except subprocess.TimeoutExpired:
        return [], b''
    open(d + '/clang.c', 'wb').write(r.stdout)
    return [plain(l) for l in run(new, ['clang.c'], d)[1].split(b'\n')], r.stderr

for run_dir in sys.argv[3:]:
    for d in sorted(os.path.join(run_dir, x) for x in os.listdir(run_dir) if x.startswith('bad')):
        files = sorted(f for f in os.listdir(d) if re.match(r'p\d\.c$', f))
        a, b = run(base, files, d), run(new, files, d)
        if a[0] == 0 and b[0] == 0:
            ours = theirs = neither = places = 0
            lines, others, paste, splices = [], None, False, 0
            for f in files:
                c, errors = expanded('clang', f, d)
                lines += c
                paste |= b'pasting formed' in errors
            for x, y in zip(a[1].split(b'\n'), b[1].split(b'\n')):
                if x == y:
                    continue
                who = verdict(plain(x), plain(y), lines)
                if who == 'base':
                    others = others if others is not None else sum((expanded('gcc', f, d)[0] for f in files), [])
                    if verdict(plain(x), plain(y), others) == 'new':
                        who = 'gcc'
                        splices += 1
                places += plain(x) == plain(y)
                ours += who == 'new'
                theirs += who == 'base'
                neither += who == '' and plain(x) != plain(y)
            if theirs:
                k = 'BASE IS AS CLANG'
            elif neither:
                k = 'undecided' + (', with an invalid ##' if paste else '')
            elif splices:
                k = 'the new build is as gcc, BASE as clang'
            elif ours:
                k = 'the new build is as clang'
            elif places:
                k = 'places only'
            else:
                k = 'no difference when run again'
        else:
            e = [re.findall(rb'error: ([^\n]*)', x[1] + x[2]) for x in (a, b)]
            k = 'exit %d and %d: ' % (a[0], b[0])
            i = next((i for i, (x, y) in enumerate(zip(*e)) if x != y), min(len(e[0]), len(e[1])))
            k += ' | '.join((z[i].decode('latin1')[:60] if i < len(z) else '-') for z in e) if e[0] != e[1] else 'the same messages, other tokens or lines'
        kinds[k].append(d)
for k, v in sorted(kinds.items(), key=lambda x: -len(x[1])):
    print(len(v), k, ' '.join(v[:4]))
