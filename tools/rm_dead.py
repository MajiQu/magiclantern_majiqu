# Removes dead static variables listed in a file of path:line:name entries (e.g. from dead_static.py).
# The declaration must end on the same line (otherwise STOP and print it). A line left without declarators
# is deleted (including its trailing comment). Usage: rm_dead.py <list.txt>  (rewrites the listed files)
# SPDX-License-Identifier: GPL-2.0-or-later
import re, sys, collections
tgt = collections.defaultdict(lambda: collections.defaultdict(set))
for l in open(sys.argv[1]):
    p, ln, n = l.strip().split(':'); tgt[p][int(ln)].add(n)
QUAL = {'static','volatile','const','unsigned','signed','int','char','short','long','struct','enum','void','float','double','register'}
def split_top(s, sep):
    out, d, cur, i, q = [], 0, '', 0, None
    while i < len(s):
        c = s[i]
        if q:
            cur += c
            if c == '\\': cur += s[i+1]; i += 1
            elif c == q: q = None
        elif c in '"\'': q = c; cur += c
        elif c in '([{': d += 1; cur += c
        elif c in ')]}': d -= 1; cur += c
        elif c == sep and d == 0: out.append(cur); cur = ''
        else: cur += c
        i += 1
    out.append(cur); return out
def find_stmt_end(line, start):   # index of ';' at nesting depth 0, outside strings and comments; -1 if none
    d, q, i = 0, None, start
    while i < len(line):
        c = line[i]
        if q:
            if c == '\\': i += 1
            elif c == q: q = None
        elif line.startswith('/*', i): j = line.find('*/', i+2); i = j + 1 if j >= 0 else len(line); 
        elif line.startswith('//', i): return -1
        elif c in '"\'': q = c
        elif c in '([{': d += 1
        elif c in ')]}': d -= 1
        elif c == ';' and d == 0: return i
        i += 1
    return -1
def decl_name(chunk):
    head = re.split(r'[\[=]', chunk, 1)[0]
    ids = [w for w in re.findall(r'[A-Za-z_]\w*', head) if w not in QUAL]
    return ids[-1] if ids else None
stop = 0; removed = collections.Counter(); dropped_lines = 0
for path, lines_t in tgt.items():
    L = open(path, encoding='utf-8', errors='surrogateescape').read().split('\n')
    for ln in sorted(lines_t, reverse=True):
        line = L[ln-1]; names = lines_t[ln]; out = ''; pos = 0; left = set(names)
        for m in re.finditer(r'\bstatic\b', line):
            if m.start() < pos: continue
            e = find_stmt_end(line, m.start())
            if e < 0: continue
            stmt = line[m.start():e]
            parts = split_top(stmt, ',')
            # type prefix = part of the first declarator before its name
            n0 = decl_name(parts[0]); k0 = re.search(r'\b%s\b' % re.escape(n0), parts[0]).start()
            prefix, parts[0] = parts[0][:k0], parts[0][k0:]
            keep = [p for p in parts if decl_name(p) not in names]
            for p in parts:
                if decl_name(p) in names: left.discard(decl_name(p)); removed[path] += 1
            out += line[pos:m.start()]
            if keep: out += prefix + ', '.join(k.strip() for k in keep) + ';'
            pos = e + 1
        out += line[pos:]
        if left: print(f"STOP {path}:{ln} nenalezeno {left}: {line[:150]}"); stop = 1; continue
        if out.strip() == '' or (re.fullmatch(r'\s*(/\*.*\*/|//.*)?\s*', out) and not re.search(r'\bstatic\b', out)):
            del L[ln-1]; dropped_lines += 1
        else: L[ln-1] = out.rstrip() if out.strip() != line.strip() else line
    if not stop: open(path, 'w', encoding='utf-8', errors='surrogateescape').write('\n'.join(L))
print('odstraneno deklaratoru', dict(removed), 'smazanych radku', dropped_lines, 'STOP' if stop else 'OK')
