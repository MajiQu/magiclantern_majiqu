# Najde statické proměnné (na úrovni souboru) s jediným výskytem identifikátoru v souboru = mrtvé deklarace.
import re, sys
for path in sys.argv[1:]:
    src = open(path, encoding='utf-8', errors='surrogateescape').read()
    # odstranit komentáře a řetězce pro počítání výskytů
    code = re.sub(r'/\*.*?\*/', lambda m: '\n'*m.group(0).count('\n'), src, flags=re.S)
    code = re.sub(r'//[^\n]*', '', code)
    code = re.sub(r'"(\\.|[^"\\])*"', '""', code)
    words = {}
    for w in re.findall(r'\b[A-Za-z_]\w*\b', code): words[w] = words.get(w, 0) + 1
    dead = []
    for ln, line in enumerate(code.split('\n'), 1):
        if not re.match(r'\s*static\b', line) or '(' in line.split('=')[0]: continue
        decl = line.split(';')[0] if ';' in line else line
        # jména deklarovaných proměnných: identifikátor před [ , = ;
        for m in re.finditer(r'\b([A-Za-z_]\w*)\s*(?=\[|=|,|;|$)', line):
            n = m.group(1)
            if n in ('static','volatile','const','int','uint32_t','uint16_t','uint8_t','int32_t','unsigned','char','short','long','struct','void','float'): continue
            if words.get(n, 0) == 1: dead.append((ln, n))
    for ln, n in dead: print(f"{path}:{ln}: {n}")
