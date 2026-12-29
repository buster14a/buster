#!/usr/bin/env python3
"""wrap.py: wraps the paragraphs and items of messages/*.txt to 79 columns."""
import glob
import re
import textwrap
for f in glob.glob('messages/*.txt'):
    head, *rest = open(f).read().strip('\n').split('\n')
    out = [head]
    for para in re.split(r'\n\s*\n', '\n'.join(rest).strip('\n')):
        out.append('')
        for item in re.split(r'\n(?=- )', para):
            text = ' '.join(l.strip() for l in item.split('\n'))
            indent = '  ' if text.startswith('- ') else ''
            # a code span stays on one line
            text = re.sub(r'`[^`]*`', lambda m: m.group(0).replace(' ', '\0'), text)
            lines = textwrap.wrap(text, 79, subsequent_indent=indent, break_long_words=False, break_on_hyphens=False)
            out += [l.replace('\0', ' ') for l in lines]
    open(f, 'w').write('\n'.join(out) + '\n')
