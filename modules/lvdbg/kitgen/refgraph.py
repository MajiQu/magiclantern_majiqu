#!/usr/bin/env python3
"""Graf odkazu lvfix.c (uklid C, 11.11.2026): prelozi lvfix.c -O0 -fno-inline -ffunction-sections -fdata-sections
(makra rozvinuta prekladacem) a z relokaci kazde sekce .text.<f> / .data.<v> / .rodata.<v> vypise hrany f -> symbol.
Pouziti: refgraph.py [--src DIR] > edges.tsv     (sloupce: odkud  kam  druh_kam[T/D/?])   nebo import: edges(src)"""
import os, re, subprocess, sys
G = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..'))
def edges(src=None, extra=(), root=None):
    root = root or G
    src = src or os.path.join(root, 'modules', 'lvfix')
    CF = (f'-O0 -fno-inline -ffunction-sections -fdata-sections -march=armv5te -D__ARM__ -nostdlib -fomit-frame-pointer -fno-strict-aliasing '
          f'-I{root}/include -Wno-format -ffast-math -fsingle-precision-constant -fno-builtin-printf -std=gnu99 -I{root}/platform/all '
          f'-I{root}/platform/all/include -I{root}/src -DMODULE -DMODULE_NAME=lvfix -DCONFIG_MAGICLANTERN -fno-section-anchors -DLVFIX_BUILD="x" -I. -w -fkeep-static-functions').split() + list(extra)
    out = os.path.join(src, '.refgraph.o')
    env = dict(os.environ, PATH='/usr/bin:' + os.environ['PATH'])
    r = subprocess.run(['arm-none-eabi-gcc'] + CF + ['-c', '-o', out, 'lvfix.c'], cwd=src, capture_output=True, text=True, env=env)
    if r.returncode:
        raise SystemExit(r.stderr[:3000])
    from elftools.elf.elffile import ELFFile
    from elftools.elf.relocation import RelocationSection
    f = open(out, 'rb'); e = ELFFile(f)
    st = e.get_section_by_name('.symtab')
    syms = list(st.iter_symbols())
    kind, bysec = {}, {}
    for y in syms:
        t = y['st_info']['type']; sh = y['st_shndx']
        if t in ('STT_FUNC', 'STT_OBJECT') and isinstance(sh, int):
            kind[y.name] = 'T' if t == 'STT_FUNC' else 'D'
            if t == 'STT_OBJECT': bysec.setdefault(sh, []).append((y['st_value'], y['st_size'], y.name))
        elif sh == 'SHN_UNDEF' and y.name:
            kind.setdefault(y.name, '?')
    res, seen = [], set()
    for sec in e.iter_sections():
        if not isinstance(sec, RelocationSection): continue
        tsec = e.get_section(sec['sh_info']); tn = tsec.name
        if tn.startswith('.text.'): cur = tn[6:]
        elif tn.startswith('.data.') or tn.startswith('.rodata.'): cur = tn.split('.', 2)[2]
        else: continue
        data = tsec.data()
        for r in sec.iter_relocations():
            y = syms[r['r_info_sym']]
            if y['st_info']['type'] == 'STT_SECTION':
                sh = y['st_shndx']; tgt = None
                if r['r_info_type'] == 2 and r['r_offset'] + 4 <= len(data):   # R_ARM_ABS32: addend v datech
                    a = int.from_bytes(data[r['r_offset']:r['r_offset'] + 4], 'little')
                    for v, sz, nm in bysec.get(sh, ()):
                        if v <= a < v + max(sz, 1): tgt = nm; break
                if tgt is None:
                    q = e.get_section(sh).name.split('.')
                    tgt = '.'.join(q[2:]) if len(q) > 2 else e.get_section(sh).name
            else:
                tgt = y.name
            if not tgt or tgt == cur or (cur, tgt) in seen: continue
            seen.add((cur, tgt))
            res.append((cur, tgt, kind.get(tgt, '?')))
    return res
if __name__ == '__main__':
    src = sys.argv[sys.argv.index('--src') + 1] if '--src' in sys.argv else None
    for a, b, k in edges(src): print(f"{a}\t{b}\t{k}")
