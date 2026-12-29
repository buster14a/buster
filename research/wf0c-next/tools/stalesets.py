#!/usr/bin/env python3
# stalesets.py BUSTER_CC DIR: a batch of seven files whose last one gets names of the second one's (wf_note_t1s_set stops at 2047, the slow ways at 2048).
# Unit 1 and 2 bring the list of short sets to 2048 by a block that goes one by one as the table of identifiers is about to grow; then names come the fast way.
# The fill units make the batch lose its identifiers (wf_idents_full), and the reset leaves the sets out that came after the 2048th.
import itertools, os, subprocess, sys
CC, D = os.path.abspath(sys.argv[1]), sys.argv[2]; os.makedirs(D, exist_ok=True)
def put(f, lines): open(os.path.join(D, f), 'w').write('\n'.join(lines) + '\n'); return f
def home(n): return ((int.from_bytes(n.encode(), 'little') * 0x9e3779b97f4a7c15 & 2**64 - 1) >> 32) >> 20 # of 4096 sets
own = {}
for t in itertools.product('abcdefghijklmnopqrstuvwxyz', repeat=3):
    own.setdefault(home('q' + ''.join(t)), 'q' + ''.join(t)) # names with a set of their own each
own = list(own.values())
SHORT = int(os.environ.get('SHORT', '2009')) # with those that the predefined names have, 2047 sets
units = [put('u1.c', ['int %s;' % n for n in own[:SHORT]])]
known = 2408; m = 4096 - 300 - known; pad = -3 * m % 2048 # up to a block's start, 300 identifiers before the table is full
fours = pad % 3; t = ['int medium_name_%d;' % i for i in range(m)] + ['extern int medium_name_0;'] * fours + ['int medium_name_0;'] * ((pad - 4 * fours) // 3)
late = own[SHORT + 1:SHORT + 1001]
units.append(put('u2.c', t + ['int %s;' % own[SHORT]] * 683 + ['int medium_name_%d;' % i for i in range(m, m + 1400)] + ['int %s;' % n for n in late]))
units += [put('f%d.c' % k, ['int fill_%d_%d;' % (k, i) for i in range(25000)]) for k in range(4)]
new = ['static int new_name_%d = %d;' % (i, i) for i in range(6500)]
units.append(put('u3.c', new + ['static int %s = %d;' % (n, 100000 + i) for i, n in enumerate(late)] + ['int main(void)', '{', '    long sum = 0;'] +
    ['    sum += new_name_%d;' % i for i in range(6500)] + ['    sum += %s;' % n for n in late] + ['    return sum == %dl ? 0 : 1;' % (sum(range(6500)) + sum(range(100000, 101000))), '}']))
r = subprocess.run([CC, '-c'] + units, cwd=D, capture_output=True); print('exit', r.returncode, r.stderr.decode()[-int(os.environ.get("KEEP", "300")):].strip())
if r.returncode == 0:
    subprocess.run(['cc', 'u3.o', '-o', 'u3'], cwd=D, check=True); print('the program returns', subprocess.run([os.path.join(D, 'u3')]).returncode, '(0 is right)')
