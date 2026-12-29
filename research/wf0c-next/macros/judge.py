# judge.py BASE NEW DIR...: who is right where mfuzz found a difference? clang -E expands each of DIR's programs, and the dump of its
# output is compared with both builds', line by line and without places. For each program that differs, prints how many of the lines
# that differ are clang's in the new build, in the base, or in neither.
import re, subprocess, sys, glob, os
base, new = (os.path.realpath(x) for x in sys.argv[1:3])
def dump(b, f, d):
    r = subprocess.run([b, '-c', f], cwd=d, capture_output=True)
    return r.returncode, re.sub(rb'@\d+ ', b' ', r.stdout).split(b'\n'), r.stdout
total = {}
for d in sys.argv[3:]:
    for f in sorted(glob.glob(d + '/p*.c')):
        f = os.path.basename(f)
        a, b = dump(base, f, d), dump(new, f, d)
        if (a[0], a[2]) == (b[0], b[2]):
            continue
        c = subprocess.run(['clang', '-w', '-E', '-P', f], cwd=d, capture_output=True)
        open(d + '/clang.c', 'wb').write(c.stdout)
        e = dump(new, 'clang.c', d)
        lines = [(x, y) for x, y in zip(a[1], b[1]) if x != y]
        clang = set(e[1])
        who = tuple(sum(z) for z in zip(*[(y in clang, x in clang, x not in clang and y not in clang) for x, y in lines])) if lines else 'places or messages only'
        total[str(who)] = total.get(str(who), 0) + 1
        print(d + '/' + f, 'new, base, neither:', who)
print(total)
