#!/usr/bin/env python3
"""kitgen.py — presun diagnostiky z lvfix do debug kitu (lvdbg) beze zmeny formatu (uklid C / UK8, 11.11.2026).

Princip: kod (funkce + jejich vlastni data) se PRESUNE doslova do modules/lvdbg/lvdbg_lvfix.c. Stav lvfix, ktery cte i produkt,
zustava v lvfix a kit ho cte pres GENEROVANOU tabulku ukazatelu `struct lvfix_dst` (lvfix_dst.h; lvfix ji preda v diag API).
V kitu jsou jmena lvfix makra `#define x (*lvdbg_lvd->x)` (promenne) / `#define f (lvdbg_lvd->f)` (funkce) ⇒ presunuty kod se
preklada beze zmeny textu (stejne formatovaci retezce, stejne podminky). Deklarace lvfix (makra, typy, extern) dostane kit
z generovaneho lvfix_decl.h (vytazeno z lvfix.c + .inc v poradi zdroje).

Rezimy:
  kitgen.py move KOREN1,KOREN2,... [--keep f,...] [--dry]   presun uzaveru korenu (funkce volane jen z presunutych + data jen jejich)
  kitgen.py gen                                             jen pregenerovat hlavicky z modules/lvfix/lvfix_dst.names
Soubory (generovane, needitovat rucne): modules/lvfix/lvfix_dst.names, lvfix_dst.h, lvfix_dst_init.inc; modules/lvdbg/lvfix_decl.h, lvfix_dst_kit.h.
"""
import os, re, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import toplevel, refgraph

W = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))   # modules/
LV = W + '/lvfix'
KD = W + '/lvdbg'
FILES = ['lvfix.c', 'lvfix_overlay.inc', 'lvfix_m0.inc', 'lvfix_og.inc']
KIT = KD + '/lvdbg_lvfix.c'
LIST = LV + '/lvfix_dst.names'
INL = LV + '/lvfix_dst.inline'
SUBST = LV + '/lvfix_dst.subst'
ID = re.compile(r'\b[A-Za-z_]\w*\b')


def L(s):   # novy text (UTF-8) do souboru cteneho jako latin1 (bajty = znaky, offsety toplevel)
    return s.encode('utf-8').decode('latin1')


def rd(p):
    return open(p, encoding='latin1').read()


def wr(p, s):
    tmp = p + '.kitgen_tmp'
    open(tmp, 'w', encoding='latin1').write(s)
    os.replace(tmp, p)


def proto_name(cl):
    """static/extern prototyp funkce -> jmeno; None = neni prototyp (promenna, ukazatel na funkci)."""
    t = ATTR.sub(' ', cl).strip()
    if '=' in t or not t.endswith(';') or '{' in t:
        return None
    m = re.search(r'([A-Za-z_]\w*)\s*\(', t)
    if not m or re.match(r'\s*\*', t[m.end():]) or m.group(1) in ('__attribute__', 'CONFIG_INT', 'CONFIG_INT_EX'):
        return None
    if re.search(r'\(\s*\*', t[:m.start() + 1]):
        return None
    return m.group(1)


class Src:
    def __init__(self):
        self.f = {}
        for fn in FILES:
            p = os.path.join(LV, fn)
            src = rd(p)
            items, _ = toplevel.scan(p)
            self.f[fn] = dict(src=src, clean=toplevel.strip(src), items=items)
        self.defs = {}    # jmeno -> [(soubor, item)]  (funkce = definice; data = static/global definice i deklarace)
        for fn, d in self.f.items():
            for it in d['items']:
                if it['kind'] in ('data', 'decl'):
                    cl = d['clean'][it['so']:it['eo']]
                    pn = proto_name(cl)
                    if pn:
                        it['names'] = [pn]; it['proto'] = 1
                    elif re.match(r'\s*static\b', cl) and 'CONFIG_INT' not in cl:
                        sp = split_decl(cl, cl)
                        if sp:
                            nn = []
                            for part in sp[1]:
                                q = split_top(part, '=')[0]
                                ids = [x for x in ID.findall(q) if x not in ('const', 'volatile', 'restrict', '__attribute__')]
                                if ids: nn.append(ids[0])
                            if nn: it['names'] = nn
                if it['kind'] in ('func', 'data', 'decl'):
                    for nm in it.get('names', []):
                        self.defs.setdefault(nm, []).append((fn, it))

    def text(self, fn, it, clean=False):
        d = self.f[fn]
        return (d['clean'] if clean else d['src'])[it['so']:it['eo']]

    def func_def(self, nm):
        for fn, it in self.defs.get(nm, []):
            if it['kind'] == 'func':
                return fn, it
        return None

    def var_def(self, nm):
        """Definice/deklarace static (nebo globalni) promenne v lvfix (ne extern, ne prototyp)."""
        best = None
        for fn, it in self.defs.get(nm, []):
            if it['kind'] not in ('data', 'decl'):
                continue
            t = self.text(fn, it, True).strip()
            if t.startswith('extern') or t.startswith('typedef') or it.get('proto'):
                continue
            if re.search(r'\b' + re.escape(nm) + r'\s*\([^()]*(\([^()]*\)[^()]*)*\)\s*[;,]', t) and not re.search(r'\(\s*\*[^)]*\b' + re.escape(nm) + r'\b', t):
                continue   # prototyp funkce
            if best is None or '=' in t or '{' in t:
                best = (fn, it)
        return best


# ---------- parsovani deklaraci ----------
def split_top(s, sep=','):
    out, d, cur = [], 0, ''
    for ch in s:
        if ch in '([{':
            d += 1
        elif ch in ')]}':
            d -= 1
        if ch == sep and d == 0:
            out.append(cur); cur = ''
        else:
            cur += ch
    out.append(cur)
    return out


ATTR = re.compile(r'__attribute__\s*\(\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)\)')


def decl_parts(clean_text, name):
    """-> (base, declarator) pro jmeno v deklaraci (clean text bez komentaru). None = neumim."""
    t = clean_text.strip().rstrip(';').strip()
    m = re.match(r'(static\s+)?CONFIG_INT(?:_EX)?\s*\(\s*"[^"]*"\s*,\s*(\w+)', t)
    if m:
        return ('int', name) if m.group(2) == name else None
    t = ATTR.sub(' ', t)
    parts = split_top(t)
    # najit cast se jmenem
    first = parts[0]
    rx = re.compile(r'(?<![\w.>])' + re.escape(name) + r'\b')
    # zaklad = z prvni casti pred deklaratorem prvniho jmena
    mm = None
    for i, p in enumerate(parts):
        q = split_top(p, '=')[0]
        if rx.search(q):
            mm = (i, q)
            break
    if mm is None:
        return None
    # deklarator prvni casti: od jmena doleva pres *, (, kvalifikatory za *
    q0 = split_top(first, '=')[0]
    # prvni identifikator deklaratoru v prvni casti = posledni jmeno, ktere neni typove slovo pred [=,;]
    nm0 = None
    for x in re.finditer(r'\b([A-Za-z_]\w*)\b', q0):
        pass
    # jmeno prvniho deklaratoru: hledame od konce: identifikator, za kterym nasleduje jen [ ] ( ) a mezery do konce
    m0 = re.search(r'([A-Za-z_]\w*)\s*((\[[^\]]*\]\s*)*|\)\s*\([^()]*(\([^()]*\)[^()]*)*\)\s*)\s*$', q0)
    mfp = re.search(r'\(\s*\*', q0)   # ukazatel na funkci / na pole: deklarator zacina "(*"
    if mfp:
        k = mfp.start() + 1
    elif m0:
        k = m0.start(1)
    else:
        return None
    while True:
        j = k
        while j > 0 and q0[j - 1].isspace():
            j -= 1
        if j > 0 and q0[j - 1] in '*(':
            k = j - 1
            continue
        mq = re.search(r'\b(const|volatile|restrict)\s*$', q0[:j])
        if mq and re.search(r'\*\s*$', q0[:mq.start()]):
            k = mq.start()
            continue
        break
    base = q0[:k]
    base = re.sub(r'\b(static|extern|inline|register)\b', ' ', base)
    base = ' '.join(base.split())
    i, q = mm
    decl = q.strip() if i > 0 else q0[k:].strip()
    return base, ' '.join(decl.split())


def split_decl(src_t, cl_t):
    """Deklarace se seznamem deklaratoru -> (zaklad_src, [deklarator(=init)_src...]) podle struktury clean textu; None = neumim."""
    st = len(cl_t) - len(cl_t.lstrip())
    c = cl_t.rstrip()
    if not c.endswith(';'):
        return None
    body_c = c[:-1]
    # hranice carek na hloubce 0
    cuts, d = [], 0
    for i, ch in enumerate(body_c):
        if ch in '([{': d += 1
        elif ch in ')]}': d -= 1
        elif ch == ',' and d == 0: cuts.append(i)
    p0_end = cuts[0] if cuts else len(body_c)
    q0 = split_top(body_c[:p0_end], '=')[0]
    m0 = re.search(r'([A-Za-z_]\w*)\s*((\[[^\]]*\]\s*)*)\s*$', q0)
    if not m0:
        mfp = re.search(r'\(\s*\*', q0)   # ukazatel na funkci: deklarator zacina "(*"
        if not mfp:
            return None
        k = mfp.start() + 1
    else:
        k = m0.start(1)
    while True:
        j = k
        while j > 0 and q0[j - 1].isspace(): j -= 1
        if j > 0 and q0[j - 1] in '*(':
            k = j - 1; continue
        break
    bounds = [k] + [x + 1 for x in cuts]
    ends = cuts + [len(body_c)]
    base = src_t[:k]
    parts = [src_t[a:b].strip() for a, b in zip(bounds, ends)]
    return base, parts


def dim_exprs(decl, name):
    """Pole v deklaratoru -> (vzor s {} misto rozmeru, [vyrazy sizeof pro kazdy rozmer]); None = neni pole."""
    m = re.match(r'^\(\s*\*[\s\w]*?\b' + re.escape(name) + r'\s*\)\s*((\[[^\]]*\]\s*)+)$', decl)
    if m:
        k = len(re.findall(r'\[', m.group(1)))
        ex = [f'sizeof((*{name}){"[0]" * i})/sizeof((*{name}){"[0]" * (i + 1)})' for i in range(k)]
        return decl[:m.start(1)] + '[{}]' * k, ex
    m = re.match(r'^([\s\*\w]*?\b' + re.escape(name) + r')\s*((\[[^\]]*\]\s*)+)$', decl)
    if m:
        k = len(re.findall(r'\[', m.group(2)))
        ex = [f'sizeof({name}{"[0]" * i})/sizeof({name}{"[0]" * (i + 1)})' for i in range(k)]
        return m.group(1) + '[{}]' * k, ex
    return None


def probe_dims(exprs):
    """Ciselne hodnoty vyrazu sizeof v kontextu lvfix.c (prekladac; tabulka stavu pak nema symbolicke rozmery zavisle na promennych lvfix)."""
    if not exprs:
        return []
    import subprocess
    G = os.path.dirname(W)
    hdr, ini = LV + '/lvfix_dst.h', LV + '/lvfix_dst_init.inc'
    old = (rd(hdr) if os.path.exists(hdr) else None, rd(ini) if os.path.exists(ini) else None)
    wr(hdr, '#ifndef LVFIX_DST_H\n#define LVFIX_DST_H\n#define LVFIX_DST_HASH 0u\n#define LVFIX_DST_N 0\nstruct lvfix_dst { int _; };\n#endif\n')
    wr(ini, 'static const struct lvfix_dst lvfix_dst = { 0 };\n')
    pr = LV + '/.kitgen_probe.c'
    wr(pr, '#include "lvfix.c"\nunsigned uk8_dims[] = {\n' + ''.join(f'    (unsigned)({x}),\n' for x in exprs) + '};\n')
    CF = (f'-O0 -march=armv5te -D__ARM__ -nostdlib -fomit-frame-pointer -fno-strict-aliasing -I{G}/include -Wno-format -ffast-math '
          f'-fsingle-precision-constant -fno-builtin-printf -std=gnu99 -I{G}/platform/all -I{G}/platform/all/include -I{G}/src -DMODULE '
          f'-DMODULE_NAME=lvfix -DCONFIG_MAGICLANTERN -fno-section-anchors -DLVFIX_BUILD="x" -I. -w').split()
    env = dict(os.environ, PATH='/usr/bin:' + os.environ['PATH'])
    o = os.path.join(LV, '.kitgen_probe.o')
    r = subprocess.run(['arm-none-eabi-gcc'] + CF + ['-c', '-o', o, '.kitgen_probe.c'], cwd=LV, capture_output=True, text=True, env=env)
    os.remove(pr)
    for p, t in zip((hdr, ini), old):
        if t is not None: wr(p, t)
    if r.returncode:
        raise SystemExit('kitgen: probe rozmeru selhal:\n' + r.stderr[:2000])
    from elftools.elf.elffile import ELFFile
    e = ELFFile(open(o, 'rb'))
    sy = [y for y in e.get_section_by_name('.symtab').iter_symbols() if y.name == 'uk8_dims'][0]
    sec = e.get_section(sy['st_shndx']); d = sec.data()[sy['st_value']:sy['st_value'] + 4 * len(exprs)]
    return [int.from_bytes(d[4 * i:4 * i + 4], 'little') for i in range(len(exprs))]


def field_of_var(base, decl, name):
    d = re.sub(r'(?<![\w.>])' + re.escape(name) + r'\b', '(*' + name + ')', decl, count=1)
    return f'{base} {d}'


def field_of_func(hdr_clean, name):
    h = ATTR.sub(' ', hdr_clean)
    h = h[:h.rfind(')') + 1] if ')' in h else h
    h = re.sub(r'\b(static|inline|extern)\b', ' ', h)
    h = ' '.join(h.split())
    return re.sub(r'(?<![\w.>])' + re.escape(name) + r'\s*\(', '(*' + name + ')(', h, count=1)


# ---------- uzaver ----------
def closure(E, roots, keep):
    out, inn, kind = {}, {}, {}
    for a, b, k in E:
        out.setdefault(a, set()).add(b); inn.setdefault(b, set()).add(a); kind[b] = k
    funcs = set(a for a, b, k in E)
    M = set(roots)
    ch = True
    while ch:
        ch = False
        for f in list(funcs - M - keep):
            if f in inn and inn[f] and all(c in M for c in inn[f]) and kind.get(f, 'T') == 'T':
                M.add(f); ch = True
    Dall = set(b for a, b, k in E if k == 'D') | set(b for a, b, k in E if k == '?' and '.' in b)
    D_only = sorted(d for d in Dall if inn.get(d) and all(c in M for c in inn[d]))
    D_sh = sorted(d for d in Dall if any(c in M for c in inn.get(d, ())) and not all(c in M for c in inn[d]))
    F_sh = sorted(set(b for a in M for b in out.get(a, ()) if kind.get(b) == 'T' and b not in M))
    return M, D_only, D_sh, F_sh, inn


# ---------- rozsah textu k presunu (cele radky + komentar nad) ----------
def line_bounds(src, off):
    a = src.rfind('\n', 0, off) + 1
    b = src.find('\n', off)
    return a, (len(src) if b < 0 else b)


def span(src, clean, so, eo):
    la, _ = line_bounds(src, so)
    _, lb = line_bounds(src, max(eo - 1, so))
    if clean[la:so].strip() == '' and clean[eo:lb].strip() == '':
        a = la
        top = a
        while top > 0:
            pa, pb = line_bounds(src, top - 1)
            if clean[pa:pb].strip() == '' and src[pa:pb].strip() != '':
                top = pa
            else:
                break
        if top < a and src[top:line_bounds(src, top)[1]].lstrip().startswith(('/*', '//')):
            a = top
        # neuzavreny komentar na konci posledniho radku polozky
        b = lb
        k = line_bounds(src, max(eo - 1, so))[0]
        while True:
            k = src.find('/*', k, lb)
            if k < 0:
                break
            if src.find('*/', k + 2, lb) < 0 and clean[k:k + 2] == '  ':
                e = src.find('*/', k)
                b = line_bounds(src, e)[1]
                break
            k += 2
        return a, min(b + 1, len(src)), True
    return so, eo, False


# ---------- generovani hlavicek ----------
def gen_headers(S, names):
    fields, inits, kmac = [], [], []
    # rozmery poli ciselne (probe prekladacem) — v kitu pred makry tabulky nesmi rozmer zaviset na promennych lvfix (E7_NR = sizeof(e7_r))
    shapes, allex = {}, []
    for nm in names:
        if S.func_def(nm):
            continue
        vd = S.var_def(nm)
        bd = decl_parts(S.text(vd[0], vd[1], True), nm) if vd else None
        de = dim_exprs(bd[1], nm) if bd else None
        if de:
            shapes[nm] = (de[0], len(allex), len(de[1])); allex += de[1]
    vals = probe_dims(allex)
    for nm in names:
        fd = S.func_def(nm)
        if fd:
            fn, it = fd
            hdr = S.f[fn]['clean'][it['so']:it['so'] + it['brace']] if it.get('brace', -1) >= 0 else S.text(fn, it, True)
            fl = field_of_func(hdr, nm)
            fields.append(fl); inits.append(f'    .{nm} = {nm},')
            if nm not in read_subst():
                kmac.append(f'#define {nm} (lvdbg_lvd->{nm})')
            continue
        vd = S.var_def(nm)
        if not vd:
            raise SystemExit(f'kitgen: nenasel jsem definici {nm}')
        fn, it = vd
        bd = decl_parts(S.text(fn, it, True), nm)
        if not bd:
            raise SystemExit(f'kitgen: neumim deklaraci {nm}: {S.text(fn, it)[:160]}')
        base, decl = bd
        if nm in shapes:
            pat, i0, k = shapes[nm]
            decl = pat.format(*vals[i0:i0 + k])
        fields.append(field_of_var(base, decl, nm))
        anon = re.match(r'(struct|union)\s*\{', base) is not None
        inits.append(f'    .{nm} = {"(void *)" if anon else ""}&{nm},')
        if nm not in read_subst():
            kmac.append(f'#define {nm} (*lvdbg_lvd->{nm})')
    body = ''.join(f'    {x};\n' for x in fields)
    h = zlib.crc32(body.encode()) & 0xFFFFFFFF
    hdr = ('/* lvfix_dst.h - GENERATED by modules/lvdbg/kitgen/kitgen.py from lvfix_dst.names (do not edit; after a change: kitgen.py gen).\n'
           ' * lvfix state table for the debug kit: pointers to the lvfix variables and functions read by the diagnostics moved to lvdbg.\n'
           ' * The kit only reads this state (it writes nothing the product uses); the hash checks that lvfix and the kit come from the same source.\n'
           ' * SPDX-License-Identifier: GPL-2.0-or-later */\n'
           '#ifndef LVFIX_DST_H\n#define LVFIX_DST_H\n'
           f'#define LVFIX_DST_HASH 0x{h:08x}u\n#define LVFIX_DST_N {len(fields)}\n'
           'struct lvfix_dst {\n' + body + '};\n#endif\n')
    wr(LV + '/lvfix_dst.h', L(hdr))
    wr(LV + '/lvfix_dst_init.inc', L('/* lvfix_dst_init.inc - GENERATED by modules/lvdbg/kitgen/kitgen.py (do not edit). Initializer of the lvfix state table for the\n'
                                      ' * debug kit (lvfix side).\n'
                                      ' * SPDX-License-Identifier: GPL-2.0-or-later */\n'
                                      'static const struct lvfix_dst lvfix_dst = {\n' + '\n'.join(inits) + '\n};\n'))
    wr(KD + '/lvfix_dst_kit.h', L('/* lvfix_dst_kit.h — GENEROVANO kitgen.py (needitovat). Jen v kitu: jmena lvfix pres tabulku stavu. */\n'
                                   'static const struct lvfix_dst *lvdbg_lvd;   /* nastavi lvdbg_lvfix_attach (kontrola hash) */\n' + '\n'.join(kmac) + '\n'))
    gen_decl(S)
    gen_inl(S)
    return h


def gen_decl(S):
    kit_ids = set(ID.findall(toplevel.strip(rd(KIT)))) if os.path.exists(KIT) else set()
    for n in read_inl():
        fd = S.func_def(n)
        if fd: kit_ids |= set(ID.findall(S.f[fd[0]]['clean'][fd[1]['so']:fd[1]['eo']]))
    out = ['/* lvfix_decl.h — GENEROVANO modules/lvdbg/kitgen/kitgen.py z lvfix.c + *.inc (needitovat; po zmene lvfix: kitgen.py gen).\n'
           ' * Deklarace lvfix pro presunutou diagnostiku v kitu: makra, typy, extern (vc. weak symbolu jinych modulu), v poradi zdroje.\n'
           ' * Bez definic a bez static (stav lvfix = lvfix_dst.h). */\n#ifndef LVFIX_DECL_H\n#define LVFIX_DECL_H\n']

    def walk(fn):
        d = S.f[fn]
        for it in d['items']:
            raw = d['src'][it['so']:it['eo']]
            cl = d['clean'][it['so']:it['eo']].strip()
            if it['kind'] == 'pp':
                m = re.match(r'#\s*include\s+"(lvfix_\w+\.inc)"', raw.strip())
                if m:
                    if m.group(1) in S.f:
                        walk(m.group(1))
                    continue
                if re.match(r'#\s*include\s+"lvfix_dst', raw.strip()):
                    continue
                ln = (subst(raw, d['clean'][it['so']:it['eo']], read_subst()) if re.match(r'#\s*define', cl) else raw).rstrip()
                if ln.rfind('/*') > ln.rfind('*/'): ln = ln[:ln.rfind('/*')].rstrip()   # viceradkovy komentar za makrem: bez konce by spolkl dalsi definice
                out.append(ln + '\n')
            elif it['kind'] in ('data', 'decl'):
                if re.match(r'(typedef\b|(struct|union|enum)\s+\w*\s*\{|enum\s*\{)', cl):
                    if re.match(r'(struct|union|enum)\s+\w*\s*\{', cl) and not re.search(r'\}\s*;\s*$', cl):
                        out.append(raw[:raw.rfind('}') + 1] + ';\n')   # struct X {...} promenna; ⇒ jen typ
                    else:
                        out.append(raw.rstrip() + '\n')
                elif cl.startswith('extern'):
                    if 'WEAK_FUNC' in cl:   # definice (weak alias na ret_0) — do kitu jen pouzite
                        pn = proto_name(re.sub(r'WEAK_FUNC\s*\(\s*\w+\s*\)', ' ', cl.replace('extern', ' ')))
                        if not pn or pn not in kit_ids:
                            continue
                    out.append(raw.rstrip() + '\n')
    walk('lvfix.c')
    out.append('#endif\n')
    wr(KD + '/lvfix_decl.h', L(out[0]) + ''.join(out[1:]))


def gen_inl(S):
    out = ['/* lvfix_inl.h — GENEROVANO kitgen.py (needitovat). Kopie static inline funkci lvfix, ktere pouziva presunuta diagnostika\n'
           ' * a zustavaji i v lvfix (ML: inline = always_inline). Jmena stavu jdou pres lvfix_dst_kit.h. */\n']
    for nm in read_inl():
        fd = S.func_def(nm)
        if not fd:
            raise SystemExit(f'kitgen: inline {nm} uz v lvfix neni — odebrat z lvfix_dst.inline')
        fn, it = fd
        out.append(subst(S.f[fn]['src'][it['so']:it['eo']], S.f[fn]['clean'][it['so']:it['eo']], read_subst()) + '\n')
    wr(KD + '/lvfix_inl.h', L(out[0]) + ''.join(out[1:]))


def read_subst():
    return [l.strip() for l in open(SUBST) if l.strip()] if os.path.exists(SUBST) else []


def subst(src, clean, names):
    """Holy identifikator (ne za . / ->, ne v retezci/komentari) -> (*lvdbg_lvd->x); idempotentni."""
    if not names:
        return src
    rx = re.compile(r'(?<![\w.>])(' + '|'.join(re.escape(n) for n in names) + r')\b')
    out, last = [], 0
    for m in rx.finditer(clean):
        a = m.start()
        if clean[max(0, a - 2):a] == '->' or clean[max(0, a - 1):a] == '.':
            continue
        out.append(src[last:a]); out.append('(*lvdbg_lvd->' + m.group(1) + ')'); last = m.end()
    out.append(src[last:])
    return ''.join(out)


def read_inl():
    return [l.strip() for l in open(INL) if l.strip()] if os.path.exists(INL) else []


def read_list():
    return [l.strip() for l in open(LIST)] if os.path.exists(LIST) else []


def main():
    mode = sys.argv[1]
    S = Src()
    if mode == 'prune':   # jmena tabulky, ktera kit uz nepouziva (po uprave kitu) — lexikalne vc. maker a inline lvfix
        body = {}
        for fn, d in S.f.items():
            for it in d['items']:
                cl = d['clean'][it['so']:it['eo']]
                m = re.match(r'\s*#\s*define\s+(\w+)', cl) if it['kind'] == 'pp' else None
                if m: body[m.group(1)] = cl
                elif it['kind'] == 'func' and it.get('names'): body.setdefault(it['names'][0] + '#f', cl)
        ext = set(ID.findall(toplevel.strip(rd(KIT))))
        for n in read_inl():
            if n + '#f' in body: ext |= set(ID.findall(body[n + '#f']))
        fr = list(ext)
        while fr:
            n = fr.pop()
            if n in body:
                for t in ID.findall(body[n]):
                    if t not in ext: ext.add(t); fr.append(t)
        old = read_list(); new = [n for n in old if n in ext]
        print('prune: odebrano', ' '.join(sorted(set(old) - set(new))))
        with open(LIST, 'w') as f: f.write('\n'.join(new) + '\n')
        h = gen_headers(S, new); print(f'gen: {len(new)} polozek, hash {h:08x}')
        return
    if mode == 'gen':
        h = gen_headers(S, read_list())
        print(f'gen: {len(read_list())} polozek, hash {h:08x}')
        return
    assert mode == 'move'
    roots = set(sys.argv[2].split(','))
    keep = set(sys.argv[sys.argv.index('--keep') + 1].split(',')) if '--keep' in sys.argv else set()
    dry = '--dry' in sys.argv
    E = refgraph.edges(LV, root=os.path.dirname(W))
    # exportovane (ne static) funkce a promenne lvfix NIKDY nepresouvat (ctou je jine moduly pres weak) — jen do tabulky
    glob = set()
    for fn, d in S.f.items():
        for it in d['items']:
            cl = d['clean'][it['so']:it['eo']].strip()
            if it['kind'] in ('func', 'data', 'decl') and not re.match(r'(static|extern|typedef)\b', cl) and not it.get('proto'):
                glob.update(it.get('names', []))
    keep |= glob
    for r in roots:
        if not S.func_def(r):
            raise SystemExit(f'koren {r} neni funkce v lvfix')
    M, D_only, D_sh, F_sh, inn = closure(E, roots, keep)
    # jen jmena definovana v lvfix (ne v hlavickach / jinych modulech)
    D_sh = [d for d in D_sh if '.' not in d and S.var_def(d)]
    F_sh = [f for f in F_sh if S.func_def(f)]
    D_move = [d for d in D_only if '.' not in d and S.var_def(d) and d not in glob]
    D_sh = sorted(set(D_sh) | set(d for d in D_only if d in glob and S.var_def(d)))
    print('M', len(M), ' '.join(sorted(M)))
    print('D_move', len(D_move), ' '.join(D_move))
    print('D_sh', len(D_sh), ' '.join(D_sh))
    print('F_sh', len(F_sh), ' '.join(F_sh))
    # sdileny stav, ktery presunuty kod ZAPISUJE (kontrola: nezavisi na nem produkt?) — lexikalne z textu M
    mt = ''
    for r in M:
        fd = S.func_def(r)
        if fd: mt += S.f[fd[0]]['clean'][fd[1]['so']:fd[1]['eo']] + '\n'
    wsh = sorted(d for d in D_sh if re.search(r'(?<![\w.>])' + re.escape(d) + r'\b(\s*\[[^\]]*\])*\s*(=(?!=)|\+=|-=|\|=|&=|\^=|<<=|>>=|\+\+|--)', mt) or re.search(r'(\+\+|--)\s*' + re.escape(d) + r'\b', mt))
    print('ZAPISUJE SDILENE (overit, ze je cte jen diagnostika):', ' '.join(wsh))
    callers = sorted(set((c, r) for r in M for c in inn.get(r, ()) if c not in M))
    print('VOLAJICI MIMO M (rucne upravit):', ' '.join(f'{c}->{r}' for c, r in callers))
    if dry:
        return
    # polozky k presunu: funkce M, data D_move, static prototypy M; pak uzaver lexikalne: inline funkce / makra / typy / extern,
    # na ktere odkazuje uz jen presunuty text (v lvfix 0 odkazu) — v poradi zdroje (lvfix.c s .inc rozvinutymi na miste #include)
    order = []   # (soubor, item) v poradi zdroje
    def walk(fn):
        for it in S.f[fn]['items']:
            cl = S.f[fn]['clean'][it['so']:it['eo']].strip()
            m = re.match(r'#\s*include\s+"(lvfix_\w+\.inc)"', S.f[fn]['src'][it['so']:it['eo']].strip()) if it['kind'] == 'pp' else None
            if m and m.group(1) in S.f:
                walk(m.group(1)); continue
            order.append((fn, it))
    walk('lvfix.c')
    def item_names(fn, it):
        cl = S.f[fn]['clean'][it['so']:it['eo']].strip()
        if it['kind'] == 'pp':
            m = re.match(r'#\s*define\s+(\w+)', cl)
            return [m.group(1)] if m else []
        if it['kind'] in ('data', 'decl') and re.match(r'typedef\b', cl):
            m = re.search(r'(\w+)\s*;\s*$', cl)
            return [m.group(1)] if m else []
        if it['kind'] in ('data', 'decl') and re.match(r'(struct|union|enum)\s+(\w+)\s*\{', cl) and re.search(r'\}\s*;\s*$', cl):
            return [re.match(r'(struct|union|enum)\s+(\w+)', cl).group(2)]
        return it.get('names', [])
    take = set()
    split_items = []   # (soubor, item, zbytek v lvfix, presun)
    for k, (fn, it) in enumerate(order):
        nms = it.get('names', [])
        cl = S.f[fn]['clean'][it['so']:it['eo']].strip()
        if it['kind'] == 'func' and nms and nms[0] in M:
            take.add(k)
        elif it['kind'] in ('data', 'decl') and nms and cl.startswith('static'):
            inM = [n for n in nms if n in M or n in D_move]
            if inM and len(inM) == len(nms):
                take.add(k)
            elif inM:
                sp = split_decl(S.f[fn]['src'][it['so']:it['eo']], S.f[fn]['clean'][it['so']:it['eo']])
                if not sp or len(sp[1]) != len(nms):
                    raise SystemExit(f'kitgen: {fn}:{it["st"]} smisena deklarace {nms} (presun jen {inM}) — rucne rozdelit')
                base, parts = sp
                keepp = [pp for pp, n in zip(parts, nms) if n not in inM]
                movep = [pp for pp, n in zip(parts, nms) if n in inM]
                split_items.append((fn, it, base + ', '.join(keepp) + ';', base + ', '.join(movep) + ';'))
    from collections import Counter
    def cnt(ks):
        c = Counter()
        for k in ks:
            fn, it = order[k]
            c.update(ID.findall(S.f[fn]['clean'][it['so']:it['eo']]))
        return c
    allk = set(range(len(order)))
    while True:
        rest, mv = cnt(allk - take), cnt(take)
        add = set()
        for k in allk - take:
            fn, it = order[k]
            cl = S.f[fn]['clean'][it['so']:it['eo']].strip()
            nms = item_names(fn, it)
            if not nms:
                continue
            kindok = (it['kind'] == 'pp' and cl.startswith('#') and re.match(r'#\s*define', cl)) or \
                     (it['kind'] == 'func' and re.match(r'static\s+(\w+\s+)*inline\b', S.f[fn]['clean'][it['so']:it['so'] + it.get('brace', 0)].strip() or '')) or \
                     (it['kind'] in ('data', 'decl') and re.match(r'(typedef|struct|union|enum|extern)\b', cl))
            if not kindok:
                continue
            own = Counter(ID.findall(S.f[fn]['clean'][it['so']:it['eo']]))
            if all(rest[n] - own[n] <= 0 for n in nms) and any(mv[n] > 0 for n in nms):
                add.add(k)
        if not add:
            break
        take |= add
    # inline funkce lvfix, ktere presunuty text pouziva, ale zustavaji v lvfix ⇒ kopie do lvfix_inl.h (kit)
    # rozsireny lexikalni set: identifikatory presunuteho textu + tela maker a inline funkci lvfix, ktere pouziva (tranzitivne)
    mv = cnt(take)
    body, inl_k = {}, {}
    for k in allk - take:
        fn, it = order[k]
        cl = S.f[fn]['clean'][it['so']:it['eo']]
        nms = item_names(fn, it)
        if it['kind'] == 'pp' and nms:
            body[nms[0]] = cl
        elif it['kind'] == 'func' and it.get('names') and re.match(r'static\s+(\w+\s+)*inline\b', S.f[fn]['clean'][it['so']:it['so'] + it.get('brace', 0)].strip() or ''):
            body[it['names'][0]] = cl; inl_k[it['names'][0]] = k
    ext = set(n for n in mv if mv[n] > 0)
    for n in read_inl():
        ext.add(n)
    fr = list(ext)
    while fr:
        n = fr.pop()
        if n in body:
            for t in ID.findall(body[n]):
                if t not in ext:
                    ext.add(t); fr.append(t)
    inl = [n for n in sorted(inl_k, key=lambda x: inl_k[x]) if n in ext]
    moved_names = set(n for k in take for n in item_names(*order[k])) | M | set(D_move)
    lex = set()
    for n in ext - moved_names - set(inl):
        fd = S.func_def(n)
        if fd and not re.match(r'static\s+(\w+\s+)*inline\b', S.f[fd[0]]['clean'][fd[1]['so']:fd[1]['so'] + fd[1].get('brace', 0)].strip() or ''):
            lex.add(n)
        elif not fd and S.var_def(n):
            lex.add(n)
    print('LEXIKALNE DO TABULKY (navic k refgraph):', ' '.join(sorted(lex - set(D_sh) - set(F_sh))))
    print('PRESUN LEXIKALNE NAVIC:', ' '.join(sorted(set(n for k in take for n in item_names(*order[k])) - M - set(D_move))))
    print('INLINE KOPIE (lvfix_inl.h):', ' '.join(inl))
    # predkontrola: kazde jmeno tabulky musi jit otypovat DRIV, nez se cokoli zapise (jinak castecny presun)
    for nm in sorted(set(read_list()) | set(D_sh) | set(F_sh) | lex):
        if S.func_def(nm):
            continue
        vd = S.var_def(nm)
        if not vd or not decl_parts(S.text(vd[0], vd[1], True), nm):
            raise SystemExit(f'kitgen: neumim otypovat {nm} — nic nezapsano')
    cuts = {fn: [] for fn in FILES}
    moved_text, moved_decl = [], []   # kod (funkce) / deklarace, makra, data, inline (nahoru do kitu — pouziva je i drive presunuty kod)
    repl = {fn: [] for fn in FILES}
    for fn, it, keept, movet in split_items:
        repl[fn].append((it['so'], it['eo'], keept))
        moved_decl.append(movet + '   /* UK8: z rozdelene deklarace lvfix */\n')
    for k in sorted(take):
        fn, it = order[k]
        d = S.f[fn]
        a, b, whole = span(d['src'], d['clean'], it['so'], it['eo'])
        cuts[fn].append((a, b, it['st']))
        t = d['src'][a:b]
        t = t if t.endswith('\n') else t + '\n'
        isinl = it['kind'] == 'func' and re.match(r'static\s+(\w+\s+)*inline\b', d['clean'][it['so']:it['so'] + it.get('brace', 0)].strip() or '')
        (moved_text if it['kind'] == 'func' and not isinl else moved_decl).append(t)
    for fn in FILES:
        d = S.f[fn]
        merged = []
        for a, b, st in sorted(cuts[fn]):
            if merged and a < merged[-1][1]:
                merged[-1] = (merged[-1][0], max(b, merged[-1][1]), merged[-1][2])
            else:
                merged.append((a, b, st))
        src = d['src']
        ops = [(a, b, '') for a, b, st in merged] + list(repl[fn])
        ops.sort()
        for i in range(1, len(ops)):
            assert ops[i][0] >= ops[i - 1][1], ('prekryv rezu', fn, ops[i - 1], ops[i])
        for a, b, t in reversed(ops):
            src = src[:a] + t + src[b:]
        if ops:
            wr(os.path.join(LV, fn), src)
    il = [n for n in read_inl()] + [n for n in inl if n not in read_inl()]
    open(INL, 'w').write('\n'.join(il) + ('\n' if il else ''))
    names = sorted(set(read_list()) | set(D_sh) | set(F_sh) | lex)
    with open(LIST, 'w') as f:
        f.write('\n'.join(names) + '\n')
    if not os.path.exists(KIT):
        wr(KIT, L('/* lvdbg_lvfix.c — diagnostika lvfix PRESUNUTA do debug kitu (UK8, 11.11.2026; nastroj modules/lvdbg/kitgen/kitgen.py).\n'
                  ' * Kod je doslova z lvfix (stejne formatovaci retezce a podminky spusteni); stav lvfix cte pres tabulku lvfix_dst\n'
                  ' * (jmena = makra v lvfix_dst_kit.h). Bez kitu nic z toho v prod neexistuje. Zapis na kartu jen pres brany lvfix (fio_ok).\n'
                  ' * LVFIX_BUILD = git describe tehoz stromu (Makefile lvdbg; lvdbg a lvfix z jednoho commitu — kontrola hash tabulky pri attach). */\n'
                  '#include "lvfix_decl.h"\n#include "../lvfix/lvfix_dst.h"\n#include "lvfix_dst_kit.h"\n#include "lvfix_inl.h"\n\n'))
    kt = rd(KIT); DM = L('/* ═══ UK8: presunute deklarace (makra, typy, extern, data, inline) ═══ */\n')
    if DM not in kt:
        ii = kt.index('#include "lvfix_inl.h"\n') + len('#include "lvfix_inl.h"\n')
        kt = kt[:ii] + DM + kt[ii:]
    ii = kt.index(DM) + len(DM)
    kt = kt[:ii] + ''.join(moved_decl) + kt[ii:]
    mk = kt.find(L('/* ═══ UK8: vstup kitu'))   # rucne psany vstup kitu zustava na konci
    wr(KIT, (kt[:mk] + ''.join(moved_text) + kt[mk:]) if mk >= 0 else kt + ''.join(moved_text))
    S2 = Src()
    allc = rd(KIT) + ''.join(d['clean'] for d in S2.f.values())
    col = sorted(n for n in names if re.search(r'(\.|->)\s*' + re.escape(n) + r'\b', allc))
    open(SUBST, 'w').write('\n'.join(col) + ('\n' if col else ''))
    print('KOLIZE se jmeny clenu (textova nahrada v kitu):', ' '.join(col))
    k = rd(KIT); wr(KIT, subst(k, toplevel.strip(k), col))
    h = gen_headers(S2, names)
    print(f'presunuto: {sum(len(v) for v in cuts.values())} polozek; tabulka {len(names)} polozek, hash {h:08x}')


if __name__ == '__main__':
    main()
