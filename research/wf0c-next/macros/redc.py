# redc.py BASE NEW DIR [SECONDS]: drops files, lines and bytes of a batch while the first token that differs in a line is BASE's in clang's output
import os, re, shutil, subprocess, sys, time
base, new = (os.path.realpath(x) for x in sys.argv[1:3])
limit = time.time() + float(sys.argv[4] if len(sys.argv) > 4 else 100)
work = '/dev/shm/redc.%d' % os.getpid()
shutil.copytree(sys.argv[3], work)
os.chdir(work)
texts = {f: open(f, 'rb').read() for f in sorted(os.listdir('.')) if re.match(r'(p\d\.c|h\d\.h)$', f)}

def plain(t):
    # Without places. How a character constant is numbered depends on what stands around it, and clang -E has moved that.
    return re.sub(rb"\b\d+:(?=')", b'', re.sub(rb'\s+', b' ', re.sub(rb'@\d+', b'', t))).strip().split(b' ')

def verdict(x, y, lines):
    """Who has the first token that differs as clang does, in the lines of clang's that begin alike? '' if clang has neither or both."""
    i = next((i for i, (p, q) in enumerate(zip(x, y)) if p != q), min(len(x), len(y)))
    said = set(b''.join(l[i:i + 1]) for l in lines if l[:i] == y[:i])
    a, b = b''.join(x[i:i + 1]) in said, b''.join(y[i:i + 1]) in said
    return 'base' if a and not b else 'new' if b and not a else ''

def run(b, files):
    r = subprocess.run([b, '-c'] + files, capture_output=True)
    return r.returncode, [plain(l) for l in r.stdout.split(b'\n')]

def bad(t):
    if time.time() > limit:
        return False
    for f in texts:
        if os.path.exists(f):
            os.unlink(f)
    for f, x in t.items():
        open(f, 'wb').write(x)
    files = [f for f in t if f[0] == 'p']
    if not files:
        return False
    a, b = run(base, files), run(new, files)
    lines = [(x, y) for x, y in zip(a[1], b[1]) if x != y]
    if a[0] != 0 or b[0] != 0 or not lines:
        return False
    right = []
    for f in files:
        try:
            c = subprocess.run(['clang', '-w', '-E', '-P', f], capture_output=True, timeout=4)
        except subprocess.TimeoutExpired:
            return False
        open('clang.c', 'wb').write(c.stdout)
        right += run(new, ['clang.c'])[1]
    return any(verdict(x, y, right) == 'base' for x, y in lines)

assert bad(texts), 'BASE is not right where NEW is wrong'
for f in list(texts):
    t = {k: v for k, v in texts.items() if k != f}
    if f[0] == 'p' and bad(t):
        texts = t
for join in (b'\n', b''):
    for f in list(texts):
        parts = texts[f].split(b'\n') if join else [bytes([c]) for c in texts[f]]
        n = max(1, len(parts) // 2)
        while n >= 1:
            i = 0
            while i < len(parts):
                q = parts[:i] + parts[i + n:]
                if bad({**texts, f: join.join(q)}):
                    parts = q
                else:
                    i += n
            n //= 2
        texts[f] = join.join(parts)
limit = time.time() + 60
bad(texts)
for f, x in texts.items():
    print('---', f)
    print(x.decode('latin1'))
for b in (base, new):
    print('==', b.split('/')[-2], *(b' '.join(l).decode('latin1') for l in run(b, [f for f in texts if f[0] == 'p'])[1]))
shutil.rmtree(work)
