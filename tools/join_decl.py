# Joins multi-line declarations 'static ... ,\n   ... ;' (no {} or () on the lines) into one line; prints the count.
# Usage: join_decl.py <file.c> [...]  (rewrites the files in place)
# SPDX-License-Identifier: GPL-2.0-or-later
import re, sys
for path in sys.argv[1:]:
    L = open(path, encoding='utf-8', errors='surrogateescape').read().split('\n'); out = []; i = 0; nj = 0
    while i < len(L):
        l = L[i]; code = re.sub(r'/\*.*?\*/|//.*', '', l)
        if re.match(r'\s*static\b', l) and '(' not in code and '{' not in code and code.rstrip().endswith(',') and not code.strip().startswith('#'):
            j = i; acc = l.rstrip()
            while True:
                j += 1; nxt = L[j]; c2 = re.sub(r'/\*.*?\*/|//.*', '', nxt)
                if '{' in c2 or '(' in c2 or '#' in c2.strip()[:1]: acc = None; break
                # append the continuation line; a trailing comment may only be on the last line (checked below)
                acc = acc + ' ' + nxt.strip()
                if ';' in c2: break
            if acc is not None and '/*' not in ''.join(L[i:j]):   # safe only when the lines before the last one carry no /* */ comment
                out.append(acc); nj += 1; i = j + 1; continue
        out.append(l); i += 1
    open(path, 'w', encoding='utf-8', errors='surrogateescape').write('\n'.join(out)); print(path, 'slouceno', nj)
