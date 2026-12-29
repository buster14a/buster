"""Cuts a C file of this repository into regions: functions, tables, declarations and preprocessor lines, each with the comment and blank lines in
front of it. The layout is Allman's, so a line that starts in column 0 decides everything. ''.join(text of all regions) is the file again."""
import re

COND = re.compile(r'pp:#(if|ifdef|ifndef|else|elif|endif)\b')
NAME = re.compile(r'([A-Za-z_]\w*)\s*\(')
SPLIT = {'struct:WfEngine', 'struct:WfHdrReplayPool', 'struct:WfDemand'} # taken member by member, since many commits change them
SKIP = {'__attribute__', '_Alignas', '__asm__', '_Static_assert', 'alignas', 'typeof', 'void', '_Pragma', 'aligned', 'section', 'cold', 'noinline',
        'always_inline', 'BUSTER_WF_SECTION', 'target'}


def strip(line):
    line = re.sub(r'"(\\.|[^"\\])*"', '""', line)
    line = re.sub(r"'(\\.|[^'\\])*'", "''", line)
    line = re.sub(r'/\*.*?\*/', '', line)
    return re.sub(r'//.*', '', line)


def key_of(lines):
    """The name of a region from its lines without the comments in front."""
    code = [strip(l) for l in lines if not l.lstrip().startswith('//')]
    code = [l for l in code if l.strip()]
    if not code:
        return 'comment:' + (lines[0].strip()[:60] if lines else '')
    first = code[0]
    if first.startswith('#'):
        m = re.match(r'#\s*(\w+)\s*([A-Za-z_]\w*)?', first)
        if m and m.group(1) == 'include':
            return 'pp:' + ' '.join(next(l for l in lines if l.startswith('#')).split('//')[0].split())
        return f'{m.group(1)}:{m.group(2) or ""}' if m.group(1) in ('define', 'undef') else 'pp:' + ' '.join(first.split())
    text = ' '.join(l.strip() for l in code)
    m = re.match(r'(typedef\s+)?(struct|union|enum)\s+([A-Za-z_]\w*)\s*(\w+)?\s*(;|\{|$)', text)
    if m:
        return f'{"typedef" if m.group(1) else m.group(2)}:{m.group(4) or m.group(3)}' if m.group(1) or m.group(5) == ';' else f'{m.group(2)}:{m.group(3)}'
    head = re.split(r'[{=]', re.sub(r'__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\)', ' ', text), maxsplit=1)[0]
    if '_Static_assert' in text[:20]:
        return 'assert:' + text[15:75]
    names = [n for n in NAME.findall(head) if n not in SKIP and not n.isupper() and not n.startswith('BUSTER_')]
    if names and '=' not in text.split('(')[0]:
        return ('def:' if any(l.startswith('{') for l in code) else 'decl:') + names[0]
    m = re.findall(r'([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*(?:__attribute__.*)?$', head.rstrip(' ;'))
    if text.startswith('BUSTER_') and not m:
        return 'macro:' + text[:60]
    if m:
        return 'data:' + m[0]
    if text.startswith('typedef'):
        return 'typedef:' + (re.findall(r'(\w+)\s*;', text) or [text[:50]])[-1]
    return 'other:' + text[:60]


def fields(name, text):
    """The members of a large struct one by one: engine.h's change in many commits."""
    out, cur, seen, depth, opened = [], [], {}, 0, False

    def close(k):
        nonlocal cur
        seen[k] = seen.get(k, 0) + 1
        out.append((f'{name}.{k}' + (f'#{seen[k]}' if seen[k] > 1 else ''), ''.join(cur)))
        cur = []
    for line in text.splitlines(True):
        cur.append(line)
        s = strip(line).strip()
        if not s:
            continue
        depth += s.count('{') - s.count('}')
        if not opened:
            if '{' in s:
                opened = True
                close('open')
        elif s.startswith('#'):
            close('pp:' + s)
        elif depth <= 0:
            close('close')
        elif depth == 1 and s.endswith(';'):
            code = ' '.join(strip(l).strip() for l in cur if strip(l).strip())
            code = re.sub(r'__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\)', '', code)
            m = re.search(r'\(\*\s*(\w+)', code) or re.search(r'([A-Za-z_]\w*)\s*(?::\s*\d+)?\s*(?:\[.*\]\s*)*;$', code)
            close(m.group(1) if m else code[:40])
    if cur:
        close('rest')
    assert ''.join(t for _, t in out) == text
    return out


def cut(text):
    """[(key, text)], keys are unique."""
    lines = text.splitlines(True)
    regions, cur, depth, cont, incomment, instring = [], [], 0, False, False, False
    seen = {}

    def close():
        nonlocal cur
        if cur:
            k = key_of(cur)
            seen[k] = seen.get(k, 0) + 1
            regions.append((k if seen[k] == 1 else f'{k}#{seen[k]}', ''.join(cur)))
            cur = []
    started = False
    for i, line in enumerate(lines):
        cur.append(line)
        if cont:
            cont = line.rstrip('\n').endswith('\\')
            if not cont and depth == 0 and not started:
                close()
            continue
        if incomment:
            incomment = '*/' not in line
            continue
        if line.startswith('/*') and '*/' not in line:
            incomment = True
            continue
        s = strip(line).rstrip()
        if not s.strip():
            continue
        if s.startswith('#'):
            if line.rstrip('\n').endswith('\\'):
                cont = True
            elif not started:
                close()
            continue
        started = True
        depth += s.count('{') - s.count('}')
        if depth == 0:
            if s.endswith(';') or (s.startswith('}') and s == '}') or (s.endswith('}') and not s.startswith(' ')):
                close()
                started = False
            elif s.startswith('BUSTER_') and s.endswith(')') and re.fullmatch(r'BUSTER_\w+\([^()]*\)', s):
                close()
                started = False
    if cur:
        close()
    out = []
    for i, (k, t) in enumerate(regions):
        if k in SPLIT:
            out += fields(k, t)
        else:
            out.append((k, t))
    # A conditional is named by the region behind it (#if, #ifdef) or in front of it (#else, #endif), so that a new pair doesn't rename all others.
    named, last, nxt, seen = [], '', [''] * (len(out) + 1), {}
    for i in range(len(out) - 1, -1, -1):
        nxt[i] = out[i][0] if not COND.match(out[i][0]) else nxt[i + 1]
    for i, (k, t) in enumerate(out):
        if COND.match(k):
            k = f"{k.split('#', 2)[0]}#{re.sub('#[0-9]+$', '', k.split('#', 1)[1])}@{nxt[i] if k.startswith('pp:#if') else last}"
            seen[k] = seen.get(k, 0) + 1
            k += f'#{seen[k]}' if seen[k] > 1 else ''
        else:
            last = k
        named.append((k, t))
    assert ''.join(t for _, t in named) == text
    assert len({k for k, _ in named}) == len(named)
    return named
