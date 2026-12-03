#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Default config presets for the release package (ML/SETTINGS/<name>/).

One table (PRESETS below) is the single source. The script
  gen    writes data/settings/<name>/crop_rec.cfg + mlv_lite.cfg from the table,
  check  verifies data/settings against the table AND against the C source:
         - every key exists as CONFIG_INT in the module that owns the .cfg file (defaults are read from there too),
         - every Crop mood index is inside its table (cm_p13, cm_p11t, cm_frt, cm_ogt, cm_ogft); every row of these
           tables must be parsed (a row the parser does not understand = error, never a silently shorter table),
         - mlv_lite Resolution / Aspect ratio equal what crop_rec cm_mlv_set() would pick (crop_rec writes them on a
           menu selection; at startup only for a 3x3 45-59.94 row (cm_raw_find) => a preset must carry them),
         - the crop_rec functions this script re-implements are unchanged: their text without comments and
           whitespace must equal PINNED below (any change, also in a branch no preset uses yet = error with a diff:
           review mlv_for() / describe() / check_table(), then update PINNED),
         - the Preview key of a 1x1 preset is the one its family reads (cm_fr 3.3K family, cm_35p CENTER_Z),
         - crop_rec and mlv_lite are core modules (a preset folder has no .en files, src/module.c),
         - names fit the core preset menu (src/config.c: 11 chars, <= 8 entries in Movie > Custom modes),
         - files are LF only (src/config.c module_config_parse stops at the first line that does not parse).
  table  prints the presets as a readable table (mode, recorded size, notes).
Exit code 0 = OK, 1 = mismatch (message on stderr).

Usage: python3 -I tools/release/presets_gen.py [gen|check|table] [--top <source tree>]
"""
import difflib
import os
import re
import sys

# name, crop_rec keys, note. Names CM1..CM8 as in the asintes package (user 25.11.: renaming in the camera = v1.1).
#  cm_mode: 1 = 1x3, 2 = 3x3, 3 = 1x1 (src: crop_rec.c "crop.cm_mode"; the 3x3 45-59.94 rows are cm_mode 2 + a cm_frt row with cp7).
# mlv_lite keys are NOT listed here: they are derived from the Crop mood choice (cm_mlv_set rules) by mlv_for().
PRESETS = [
    ("CM1",      dict(cm_mode=1, cm_preset=0, cm_ar=0), "1x3 anamorphic 5.7K 2.46:1 (FIRE)"),
    ("CM2",      dict(cm_mode=1, cm_preset=1, cm_ar=1), "1x3 anamorphic 5.4K 2.39:1"),
    ("CM3",      dict(cm_mode=1, cm_preset=5, cm_ar=3), "1x3 anamorphic 4.1K 16:9"),
    ("CM4",      dict(cm_mode=3, cm_p11=0, cm_fr=3), "1x1 3.3K 16:9, Preview Full"),
    ("CM5",      dict(cm_mode=3, cm_p11=15, cm_35p=3), "1x1 4K 2.71 (X0), Preview Full"),
    ("CM6",      dict(cm_mode=3, cm_og=1, cm_ogfps=2, cm_ogp=0), "1x1 5.8K 3:2 full sensor, 5 fps"),
    ("CM7",      dict(cm_mode=2, cm_p33=1, cm_hfr=0), "3x3 1080p 16:9 23.976 (native readout)"),
    ("CM8",      dict(cm_mode=2, cm_p33=1, cm_hfr=1), "3x3 1080p 16:9 39 fps"),
]
COMMON = dict(bitdepth=0)   # crop.bitdepth 0 = 14 bit (Crop mood > Bit depth)

MAX_NAME = 11        # src/config.c config_preset_scan: snprintf(..., 12, "%s", file.name)
MAX_MOVIE_MENU = 8   # src/config.c cfg_menusmovie "Custom modes": .max = 9 => indices 2..9 = 8 presets

# crop_rec.c functions re-implemented below (mlv_for, describe, check_table), as of fx872 (02.12.2026: 1x3 ratio tables
# cm_13ai / cm_13as at file scope, 3x3 45-59.94 = mlv_lite 1:2). Compared without comments and whitespace.
PINNED = {
    "cm_mlv_set": """
        static void cm_mlv_set(void)
        {
            if (cm_ogc()) {
                cm_pick(cm_raw_res, 11, "5796");
                cm_pick(cm_raw_ar, 12, "3:2");
                return;
            }
            if (cm_mode == 1) {
                cm_pick(cm_raw_res, 11, "5796");
                cm_pick(cm_raw_ar, cm_13ai[cm_ari()], cm_13as[cm_ari()]);
            }
            if (cm_mode == 2) {
                cm_pick(cm_raw_res, 4, "1920");
                if (cm_fr_cfg()->cp7) cm_pick(cm_raw_ar, 17, "1:2");
                else if (cm_p33 == 1) cm_pick(cm_raw_ar, 10, "16:9"); else cm_pick(cm_raw_ar, 12, "3:2");
            }
            if (cm_mode == 3) {
                cm_pick(cm_raw_res, CM_P11.ri, CM_P11.rs);
                cm_pick(cm_raw_ar, CM_P11.ai, CM_P11.as);
            }
        }""",
    "cm_ogc": "static int cm_ogc(void) { return (cm_mode == 3 && (cm_og & 1)) ? 1 : (cm_mode == 1 && (cm_og & 2)) ? 2 : 0; }",
    "cm_ari": "static int cm_ari(void) { return (unsigned)cm_ar < (unsigned)CM_AR_N ? (int)cm_ar : 0; }",
    "cm_norm": "static void cm_norm(void) { if (cm_fr != 4 && cm_fr != 2 && cm_fr != 5) cm_fr = 3;"
               " if (cm_35p != 0 && cm_35p != 5 && cm_35p != 2) cm_35p = 3; }",
    "cm_fr_row": "static int cm_fr_row(int id) { for (int i = 0; i < CM_FR_N; i++) if (cm_frt[i].id == id) return i; return 0; }",
    "cm_fr_cfg": "static const cm_fr_t * cm_fr_cfg(void) { return &cm_frt[cm_mode == 2 ? cm_fr_row(cm_hfr) : CM_FR_40]; }",
    "cm_33h": "static int cm_33h(void) { const cm_fr_t * r = cm_fr_req(); return (cm_p33 == 1 && !r->cp7 && r->h > 1080) ? 1080 : r->h; }",
    "cm_czf": "static inline int cm_czf(int x5w) { return x5w == 1795 || x5w == 1905 || x5w == 1545 || x5w == 2025; }",
}
CM_FR_VALID = (2, 3, 4, 5)    # cm_norm: other cm_fr values => 3
CM_35P_VALID = (0, 2, 3, 5)   # cm_norm: other cm_35p values => 3
CZF_X5W = (1795, 1905, 1545, 2025)   # cm_czf: CENTER_Z rows => Preview key cm_35p
FR_X5W = 1635                 # 3.3K / 3K / 2.8K / 2.5K rows => Preview key cm_fr (cm_prv select)


def die(msg):
    sys.stderr.write("presets: " + msg + "\n")
    sys.exit(1)


def read(top, rel):
    p = os.path.join(top, rel)
    with open(p, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def need(text, snippet, where):
    if snippet not in text:
        die("source changed - expected text not found in %s: %s" % (where, snippet))


def strip_comments(src):
    """C source without /* */ and // comments (string and char literals kept)."""
    out, i, n = [], 0, len(src)
    while i < n:
        c = src[i]
        if c in "\"'":
            j = i + 1
            while j < n and src[j] != c:
                j += 2 if src[j] == "\\" else 1
            out.append(src[i:j + 1])
            i = j + 1
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            i = n if j < 0 else j + 2
            out.append(" ")
        elif src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def norm_c(text):
    """Whitespace-insensitive form of C code (comments already removed)."""
    text = re.sub(r"\s+", " ", text).strip()
    return re.sub(r"\s*([-(){}\[\];,=<>!&|?:+*/.])\s*", r"\1", text)


def c_function(code, name):
    """Definition of function `name` (from its return type to the matching brace) in comment-free code."""
    m = re.search(r"(?m)^[ \t]*(?:static\s+)?(?:inline\s+)?(?:const\s+)?\w+\s*\*?\s*\b%s\s*\([^;{)]*\)\s*\{" % re.escape(name), code)
    if not m:
        die("function %s not found in crop_rec.c" % name)
    depth, i = 0, m.end() - 1
    while i < len(code):
        depth += {"{": 1, "}": -1}.get(code[i], 0)
        if depth == 0:
            return code[m.start():i + 1]
        i += 1
    die("function %s: no closing brace" % name)


def block(text, start):
    i = text.find(start)
    if i < 0:
        die("table not found: " + start)
    j = text.find("};", i)
    return text[i:j]


def rows(text, start, row_re, row_start_re):
    """All rows of a C table; each `{` that starts a row must be matched by row_re (never a silently shorter table)."""
    b = strip_comments(block(text, start))
    b = b[b.find("{") + 1:]   # skip the "= {" of the array itself
    found = list(re.finditer(row_re, b))
    n = len(re.findall(row_start_re, b))
    if len(found) != n:
        die("%s: parsed %d of %d rows - the row format changed, update presets_gen.py" % (start, len(found), n))
    return found


def config_keys(top, module):
    keys = {}
    d = os.path.join(top, "modules", module)
    for fn in sorted(os.listdir(d)):
        if fn.endswith(".c"):
            for m in re.finditer(r'CONFIG_INT\(\s*"([^"]+)"\s*,\s*(\w+)\s*,\s*([^)]+)\)', read(top, os.path.join("modules", module, fn))):
                keys[m.group(1)] = m.group(3).strip()
    return keys


def decl_re(decl):
    """Regex of a C declaration, any whitespace between its tokens."""
    return r"\s*".join(re.escape(t) for t in decl.split()) + r"\s*=\s*\{([^}]*)\}"


def int_list(text, decl):
    m = re.search(decl_re(decl), text)
    if not m:
        die("table not found: " + decl)
    return [int(x, 0) for x in m.group(1).split(",")]


def str_list(text, decl):
    m = re.search(decl_re(decl), text)
    if not m:
        die("table not found: " + decl)
    return re.findall(r'"([^"]*)"', m.group(1))


class Src:
    def __init__(self, top):
        cr = read(top, "modules/crop_rec/crop_rec.c")
        ml = read(top, "modules/mlv_lite/mlv_lite.c")
        cf = read(top, "src/config.c")
        crc = strip_comments(cr)
        self.cr_keys = config_keys(top, "crop_rec")
        self.ml_keys = config_keys(top, "mlv_lite")
        # functions re-implemented here: any change => the model below must be reviewed
        for name, want in PINNED.items():
            have = c_function(crc, name)
            if norm_c(have) != norm_c(want):
                diff = "\n".join(difflib.unified_diff(norm_c(want).split(";"), norm_c(have).split(";"),
                                                      "PINNED " + name, "crop_rec.c " + name, lineterm="", n=1))
                die("crop_rec.c %s() changed - review mlv_for() / describe() / check_table() and update PINNED:\n%s" % (name, diff))
        self.p13 = [(m.group(1), int(m.group(2))) for m in
                    rows(cr, "static const cm_p13_t cm_p13[] =", r'\{\s*"([^"]+)",\s*(\d+),\s*"[^"]+"\s*\}', r'\{\s*"')]
        self.p11 = [dict(name=m.group(1), ai=int(m.group(2)), as_=m.group(3), h=int(m.group(4)), x5w=int(m.group(5)),
                         w=int(m.group(6)), ri=int(m.group(7)), rs=m.group(8)) for m in
                    rows(cr, "static const cm_p11_t cm_p11t[] =",
                         r'\{\s*"([^"]+)",\s*(\d+),\s*"([^"]+)",\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*"([^"]+)"', r'\{\s*"')]
        # cm_fr_t { id, fps1k, lbl, a, b, h3, h4, h, cp7, hn } - hn = 0 or "<Resolution> <Aspect ratio>" (45-59.94 rows)
        self.frt = [dict(id=int(m.group(1)), fps1k=int(m.group(2)), lbl=m.group(3), h=int(m.group(4)), cp7=int(m.group(5)),
                         hn=m.group(6)) for m in
                    rows(cr, "static const cm_fr_t cm_frt[] =",
                         r'\{\s*(\d+),\s*(\d+),\s*"([^"]+)",\s*\w+,\s*\w+,\s*\w+,\s*\w+,\s*(\d+),\s*(\d+),\s*(?:0|"([^"]*)")\s*\}',
                         r'\{\s*\d')]
        m = re.search(r'#define CM_AR_N (\d+)', cr)
        self.ar_n = int(m.group(1))
        self.w57 = int_list(cr, "static const int cm_57w[CM_AR_N]")
        self.h57 = int_list(cr, "static const int cm_57h[CM_AR_N]")
        self.ai13 = int_list(cr, "static const int cm_13ai[CM_AR_N]")      # mlv_lite Aspect ratio index per cm_ar (cm_mlv_set)
        self.as13 = str_list(cr, "static const char * cm_13as[CM_AR_N]")
        if not len(self.w57) == len(self.h57) == len(self.ai13) == len(self.as13) == self.ar_n:
            die("1x3 tables cm_57w / cm_57h / cm_13ai / cm_13as do not have CM_AR_N = %d entries" % self.ar_n)
        self.og = [(m.group(1), int(m.group(2)), int(m.group(3))) for m in
                   rows(cr, "static const cm_og_t cm_ogt[3] =", r'\{\s*"([^"]+)",\s*\d+,\s*\d+,\s*(\d+),\s*(\d+),', r'\{\s*"')]
        self.ogf = [m.group(1) for m in rows(cr, "static const cm_ogf_t cm_ogft[3] =", r'\{\s*"([^"]+)",\s*\d+\s*\}', r'\{\s*"')]
        self.ar_ch = re.findall(r'"([^"]+)"', re.search(r'aspect_ratio_choices\[\] =\s*\{([^}]*)\}', ml).group(1))
        self.res_ch = re.findall(r'"([^"]+)"', re.search(r'#define\s+RESOLUTION_CHOICES_X\s+CHOICES\(([^)]*)\)', ml).group(1))
        for s in ('snprintf(\n                         config_preset_choices[config_preset_num], 12,',
                  '.name = "Custom modes",\n        .priv = &config_new_preset_index,\n        .min = 0,\n        .max = 9,'):
            need(cf, s, "src/config.c")
        need(cf, "if( !new_config ) return;", "src/config.c module_config_parse")
        core = re.search(r'char \*core_modules\[\] = \{([^}]*)\}', read(top, "src/module.c"))
        if not core or not {"crop_rec", "mlv_lite"} <= set(re.findall(r'"([^"]+)"', core.group(1))):
            die("src/module.c: crop_rec / mlv_lite are not core modules - a preset folder (no .en files) would not load them")

    def val(self, k, key):
        """Value of crop.<key> in a preset: the table, otherwise the CONFIG_INT default (= what the camera starts with)."""
        return k[key] if key in k else int(self.cr_keys["crop." + key], 0)

    def ogc(self, k):   # = cm_ogc
        mode, og = k["cm_mode"], self.val(k, "cm_og")
        return 1 if mode == 3 and og & 1 else 2 if mode == 1 and og & 2 else 0

    def ari(self, k):   # = cm_ari
        a = self.val(k, "cm_ar")
        return a if 0 <= a < self.ar_n else 0

    def fr_cfg(self, k):   # = cm_fr_cfg for cm_mode 2 (cm_fr_row: unknown id => row 0)
        hfr = self.val(k, "cm_hfr")
        return next((r for r in self.frt if r["id"] == hfr), self.frt[0])


def pick(choices, idx, val, what):
    """cm_pick(): writes idx only when choices[idx] == val, otherwise the mlv_lite value stays unchanged (= a silent bug)."""
    if not (0 <= idx < len(choices)) or choices[idx] != val:
        die("%s: cm_pick(%d, \"%s\") would be ignored by crop_rec (choices[%d] = %s)"
            % (what, idx, val, idx, choices[idx] if 0 <= idx < len(choices) else "out of range"))
    return idx


def mlv_for(s, name, k):
    """= cm_mlv_set() (PINNED) for the preset's keys, without the player / T2 override."""
    mode = k["cm_mode"]
    if s.ogc(k):
        return dict(res_x=pick(s.res_ch, 11, "5796", name), ar=pick(s.ar_ch, 12, "3:2", name))
    if mode == 1:
        a = s.ari(k)
        return dict(res_x=pick(s.res_ch, 11, "5796", name), ar=pick(s.ar_ch, s.ai13[a], s.as13[a], name))
    if mode == 2:
        if s.fr_cfg(k)["cp7"]:
            ar = pick(s.ar_ch, 17, "1:2", name)   # 45-59.94: max height = full readout of the 720p preset
        elif s.val(k, "cm_p33") == 1:
            ar = pick(s.ar_ch, 10, "16:9", name)
        else:
            ar = pick(s.ar_ch, 12, "3:2", name)
        return dict(res_x=pick(s.res_ch, 4, "1920", name), ar=ar)
    if mode == 3:
        p = s.p11[s.val(k, "cm_p11")]
        return dict(res_x=pick(s.res_ch, p["ri"], p["rs"], name), ar=pick(s.ar_ch, p["ai"], p["as_"], name))
    die("%s: cm_mode %d has no preset rule" % (name, mode))


def describe(s, k):
    mode, og = k["cm_mode"], s.ogc(k)
    if og:
        n, w, h = s.og[og]
        return "%s %s %dx%d @ %s fps" % ("1x1" if og == 1 else "1x3", n, w, h, s.ogf[s.val(k, "cm_ogfps")] if og == 1 else "15")
    if mode == 1:
        a = s.ari(k)
        return "1x3 %s %dx%d (x3 = %d) @ 23.976" % (s.p13[s.val(k, "cm_preset")][0], s.w57[a], s.h57[a], 3 * s.w57[a])
    if mode == 2:   # cm_33h / cm_33ar; 45-59.94 = full readout, ratio from the row name
        row, p33 = s.fr_cfg(k), s.val(k, "cm_p33")
        h = 1080 if p33 == 1 and not row["cp7"] and row["h"] > 1080 else row["h"]
        ar = row["hn"].split(" ", 1)[1] if row["cp7"] else "16:9" if p33 == 1 else "3:2"
        return "3x3 1920x%d %s @ %s" % (h, ar, row["lbl"])
    p = s.p11[s.val(k, "cm_p11")]
    return "1x1 %s %dx%d @ 23.976" % (p["name"], p["w"], p["h"])


def check_table(s):
    names = [p[0] for p in PRESETS]
    if len(names) > MAX_MOVIE_MENU:
        die("%d presets > %d selectable in Movie > Custom modes" % (len(names), MAX_MOVIE_MENU))
    if len(set(n.lower() for n in names)) != len(names):
        die("duplicate preset name (FAT names are case insensitive)")
    for name, k, _ in PRESETS:
        if len(name) > MAX_NAME or not re.fullmatch(r"[0-9A-Za-z._-]+", name) or name.startswith(".") \
                or name.upper().endswith((".KEY", ".MOD")):
            die("bad preset name '%s' (max %d chars, no spaces, not .KEY/.MOD)" % (name, MAX_NAME))
        for key in list(k) + list(COMMON):
            if "crop." + key not in s.cr_keys:
                die("%s: crop.%s is not a crop_rec CONFIG_INT" % (name, key))
        m = k["cm_mode"]
        if m not in (1, 2, 3):
            die("%s: cm_mode %d" % (name, m))
        if m == 1 and not (0 <= k["cm_preset"] < len(s.p13) and s.p13[k["cm_preset"]][1] == k["cm_ar"] and 0 <= k["cm_ar"] < s.ar_n):
            die("%s: cm_preset %d / cm_ar %d do not match cm_p13" % (name, k["cm_preset"], k["cm_ar"]))
        if m == 3 and not 0 <= s.val(k, "cm_p11") < len(s.p11):
            die("%s: cm_p11 %d outside cm_p11t (%d rows)" % (name, s.val(k, "cm_p11"), len(s.p11)))
        if m == 2:
            if s.val(k, "cm_hfr") not in [r["id"] for r in s.frt]:
                die("%s: cm_hfr %d is not a cm_frt id" % (name, s.val(k, "cm_hfr")))
            if s.fr_cfg(k)["cp7"]:
                die("%s: cm_hfr %d = 45-59.94 row: runs only in Canon 720p 50/60 (cm_fr_720), in 1080p it stays native"
                    " (cm_ui_bad) - not a release preset" % (name, s.val(k, "cm_hfr")))
        if "cm_fr" in k and k["cm_fr"] not in CM_FR_VALID or "cm_35p" in k and k["cm_35p"] not in CM_35P_VALID:
            die("%s: Preview value would be normalised by cm_norm" % name)
        if m == 3 and not s.ogc(k):
            x5w = s.p11[s.val(k, "cm_p11")]["x5w"]
            if "cm_35p" in k and x5w not in CZF_X5W or "cm_fr" in k and x5w != FR_X5W:
                die("%s: Preview key %s is not read by %s (x5w %d)" % (name, "cm_35p" if "cm_35p" in k else "cm_fr",
                                                                    s.p11[s.val(k, "cm_p11")]["name"], x5w))
        if s.val(k, "cm_og") and not 0 <= s.val(k, "cm_ogfps") < len(s.ogf):
            die("%s: cm_ogfps" % name)
        for mk in ("raw.res_x", "raw.aspect.ratio"):
            if mk not in s.ml_keys:
                die("mlv_lite key %s missing" % mk)


def files_for(s, name, k):
    cr = "# Config file for module crop_rec (crop_rec.mo)\n\n" + \
         "".join("crop.%s = %d\n" % (key, val) for key, val in list(k.items()) + list(COMMON.items()))
    m = mlv_for(s, name, k)
    ml = "# Config file for module mlv_lite (mlv_lite.mo)\n\n" + \
         "raw.res_x = %d\nraw.aspect.ratio = %d\n" % (m["res_x"], m["ar"])
    return {"crop_rec.cfg": cr, "mlv_lite.cfg": ml}


def main():
    args = sys.argv[1:]
    top = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    if "--top" in args:
        i = args.index("--top")
        top = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    cmd = args[0] if args else "check"
    s = Src(top)
    check_table(s)
    out = os.path.join(top, "data", "settings")
    if cmd == "gen":
        for name, k, _ in PRESETS:
            d = os.path.join(out, name)
            os.makedirs(d, exist_ok=True)
            for fn, txt in files_for(s, name, k).items():
                tmp = os.path.join(d, fn + ".tmp")
                with open(tmp, "w", encoding="ascii", newline="\n") as f:
                    f.write(txt)
                os.replace(tmp, os.path.join(d, fn))
        print("presets: generated %d in %s" % (len(PRESETS), out))
        cmd = "check"
    if cmd == "check":
        want = {name: files_for(s, name, k) for name, k, _ in PRESETS}
        have = sorted(d for d in os.listdir(out) if os.path.isdir(os.path.join(out, d))) if os.path.isdir(out) else []
        if sorted(want) != have:
            die("data/settings folders %s != table %s" % (have, sorted(want)))
        for name, files in want.items():
            d = os.path.join(out, name)
            if sorted(os.listdir(d)) != sorted(files):
                die("%s: files %s != %s" % (name, sorted(os.listdir(d)), sorted(files)))
            for fn, txt in files.items():
                raw = open(os.path.join(d, fn), "rb").read()
                if b"\r" in raw:
                    die("%s/%s: CR found (core parser would stop reading the file)" % (name, fn))
                if raw.decode("ascii") != txt:
                    die("%s/%s differs from the table - run: presets_gen.py gen" % (name, fn))
                for line in txt.split("\n"):
                    if line and not line.startswith("#") and not re.fullmatch(r"[\w.\-]+ = -?\d+", line):
                        die("%s/%s: line does not parse: %r" % (name, fn, line))
        print("presets: check OK (%d presets, keys + tables + pinned cm_mlv_set rules + names + LF)" % len(want))
        return 0
    if cmd == "table":
        for name, k, note in PRESETS:
            m = mlv_for(s, name, k)
            print("%-9s %-48s mlv %s / %-7s %s" % (name, describe(s, k), s.res_ch[m["res_x"]], s.ar_ch[m["ar"]], note))
        return 0
    die("unknown command " + cmd)


if __name__ == "__main__":
    sys.exit(main())
