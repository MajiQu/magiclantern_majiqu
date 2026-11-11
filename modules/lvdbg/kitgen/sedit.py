"""Bezpecna textova nahrada v souborech lvfix/lvdbg (latin1 = bajty, novy text UTF-8 prevedeny; zapis atomicky, assert poctu)."""
import os
class Ed:
    def __init__(self, p):
        self.p = p; self.s = open(p, encoding='latin1').read()
    @staticmethod
    def L(x): return x.encode('utf-8').decode('latin1')
    def rep(self, old, new, cnt=1):
        o, n = self.L(old), self.L(new)
        k = self.s.count(o)
        assert k == cnt, (self.p, k, old[:160])
        self.s = self.s.replace(o, n)
    def save(self):
        t = self.p + '.sedit_tmp'
        with open(t, 'w', encoding='latin1') as f: f.write(self.s)
        os.replace(t, self.p)
