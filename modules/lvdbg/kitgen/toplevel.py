#!/usr/bin/env python3
"""Top-level polozky C souboru (11.11.2026, uklid A): pro kazdou polozku na hloubce 0 (definice funkce, deklarace,
promenna/tabulka, # radek) vypise: start konec druh jmena. Ignoruje komentare, retezce, znaky.
Pouziti: toplevel.py soubor.c                       -> TSV polozek
         toplevel.py soubor.c --refs IDENT...         -> kde (ktera polozka, radky) se identifikator vyskytuje"""
import re
import sys


def strip(src):
    out = []
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        if src.startswith('/*', i):
            j = src.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', src[i:j]))
            i = j
        elif src.startswith('//', i):
            j = src.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i))
            i = j
        elif c in '"\'':
            j = i + 1
            while j < n and src[j] != c:
                if src[j] == '\\':
                    j += 1
                j += 1
            out.append(c + re.sub(r'[^\n]', ' ', src[i + 1:j]) + c)
            i = j + 1
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def scan(path):
    clean = strip(open(path, encoding='latin1').read())
    lines = clean.split('\n')
    lo = [0]
    for l in lines:
        lo.append(lo[-1] + len(l) + 1)
    items = []
    bd = pd = 0
    cur = None          # dict(st, en, hdr, brace)
    cont_pp = False
    for ln, l in enumerate(lines, 1):
        s = l.strip()
        if cont_pp or (s.startswith('#') and bd == 0 and cur is None):
            if not cont_pp:
                items.append(dict(st=ln, en=ln, kind='pp', names=[s[:90]], so=lo[ln - 1], eo=lo[ln] - 1))
            else:
                items[-1]['en'] = ln
                items[-1]['eo'] = lo[ln] - 1
            cont_pp = l.rstrip().endswith('\\')
            continue
        if s.startswith('#'):
            continue        # #if uvnitr funkce / polozky
        for ci, ch in enumerate(l):
            off = lo[ln - 1] + ci
            if cur is None:
                if ch.isspace():
                    continue
                cur = dict(st=ln, en=ln, hdr='', brace=-1, so=off)
            if bd == 0:
                cur['hdr'] += ch
            if ch in '([':
                pd += 1
            elif ch in ')]':
                pd -= 1
            elif ch == '{':
                if bd == 0 and cur['brace'] < 0:
                    cur['brace'] = len(cur['hdr']) - 1
                bd += 1
            elif ch == '}':
                bd -= 1
                if bd == 0:
                    h = cur['hdr'][:cur['brace']]
                    if re.search(r'\)\s*$', h) and '=' not in h:
                        cur['en'] = ln
                        cur['eo'] = off + 1
                        cur['kind'] = 'func'
                        m = re.findall(r'([A-Za-z_]\w*)\s*\(', h)
                        nm = [x for x in m if x not in ('__attribute__', 'section', 'used', 'aligned', 'noinline', 'unused')]
                        cur['names'] = nm[:1]
                        items.append(cur)
                        cur = None
            elif ch == ';' and bd == 0 and pd == 0:
                cur['en'] = ln
                cur['eo'] = off + 1
                h = cur['hdr']
                cur['kind'] = 'data' if cur['brace'] >= 0 else 'decl'
                m = re.search(r'CONFIG_INT(?:_EX)?\s*\(\s*"[^"]*"\s*,\s*(\w+)', h)
                if m:
                    cur['names'] = [m.group(1)]
                else:
                    h2 = h
                    for _ in range(4):
                        h2 = re.sub(r'\{[^{}]*\}', ' ', h2)
                    h2 = re.sub(r'__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\)', ' ', h2)
                    h2 = re.sub(r'=[^,;]*', ' ', h2)
                    nm = re.findall(r'([A-Za-z_]\w*)\s*(?:\[[^\]]*\]\s*)*(?=[,;])', h2)
                    fm = re.findall(r'([A-Za-z_]\w*)\s*\([^()]*(?:\([^()]*\)[^()]*)*\)\s*;', h2)   # prototyp
                    cur['names'] = nm or fm
                items.append(cur)
                cur = None
        if cur is not None:
            cur['en'] = ln
            if bd == 0:
                cur['hdr'] += ' '
    return items, lines


if __name__ == '__main__':
    items, lines = scan(sys.argv[1])
    if '--refs' in sys.argv:
        for idn in sys.argv[sys.argv.index('--refs') + 1:]:
            rx = re.compile(r'\b' + re.escape(idn) + r'\b')
            for it in items:
                hits = [k for k in range(it['st'], it['en'] + 1) if rx.search(lines[k - 1])]
                if hits:
                    print(f"{idn}\t{it['kind']}\t{','.join(it.get('names', []))}\t{it['st']}-{it['en']}\t{len(hits)}x\t{hits[:8]}")
    else:
        for it in items:
            print(f"{it['st']}\t{it['en']}\t{it['kind']}\t{' '.join(it.get('names', []))}")
