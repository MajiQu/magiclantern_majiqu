#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Default config presets for the release package (ML/SETTINGS/<name>/).

One table (PRESETS below) is the single source. The script
  gen    writes data/settings/<name>/crop_rec.cfg + mlv_lite.cfg from the table,
  check  verifies data/settings against the table AND against the C source:
         - every key exists as CONFIG_INT in the module that owns the .cfg file,
         - every Crop mood index is inside its table (cm_p13, cm_p11t, cm_frt, cm_ogt),
         - mlv_lite Resolution / Aspect ratio equal what crop_rec cm_mlv_set() would pick
           (crop_rec sets them only on a menu selection, never at startup => a preset must carry them),
         - names fit the core preset menu (src/config.c: 11 chars, <= 8 entries in Movie > Custom modes),
         - files are LF only (src/config.c module_config_parse stops at the first line that does not parse).
  table  prints the presets as a readable table (mode, recorded size, notes).
Exit code 0 = OK, 1 = mismatch (message on stderr).

Usage: python3 -I tools/release/presets_gen.py [gen|check|table] [--top <source tree>]
"""
import os
import re
import sys

# name, crop_rec keys, note. Names CM1..CM8 as in the asintes package (user 25.11.: renaming in the camera = v1.1).
#  cm_mode: 1 = 1x3, 2 = 3x3, 3 = 1x1 (src: crop_rec.c "crop.cm_mode").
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


def block(text, start):
    i = text.find(start)
    if i < 0:
        die("table not found: " + start)
    j = text.find("};", i)
    return text[i:j]


def config_keys(top, module):
    keys = {}
    d = os.path.join(top, "modules", module)
    for fn in sorted(os.listdir(d)):
        if fn.endswith(".c"):
            for m in re.finditer(r'CONFIG_INT\(\s*"([^"]+)"\s*,\s*(\w+)\s*,\s*([^)]+)\)', read(top, os.path.join("modules", module, fn))):
                keys[m.group(1)] = m.group(3).strip()
    return keys


class Src:
    def __init__(self, top):
        cr = read(top, "modules/crop_rec/crop_rec.c")
        ml = read(top, "modules/mlv_lite/mlv_lite.c")
        cf = read(top, "src/config.c")
        self.cr_keys = config_keys(top, "crop_rec")
        self.ml_keys = config_keys(top, "mlv_lite")
        self.p13 = [(m.group(1), int(m.group(2))) for m in
                    re.finditer(r'\{\s*"([^"]+)",\s*(\d+),\s*"[^"]+"\s*\}', block(cr, "static const cm_p13_t cm_p13[] ="))]
        self.p11 = []
        for m in re.finditer(r'\{\s*"([^"]+)",\s*(\d+),\s*"([^"]+)",\s*(\d+),\s*(\d+),\s*(\d+),\s*(\d+),\s*"([^"]+)"',
                             block(cr, "static const cm_p11_t cm_p11t[] =")):
            self.p11.append(dict(name=m.group(1), ai=int(m.group(2)), as_=m.group(3), h=int(m.group(4)),
                                 w=int(m.group(6)), ri=int(m.group(7)), rs=m.group(8)))
        self.frt = [dict(id=int(m.group(1)), fps1k=int(m.group(2)), lbl=m.group(3), h=int(m.group(4)), cp7=int(m.group(5)))
                    for m in re.finditer(r'\{\s*(\d+),\s*(\d+),\s*"([^"]+)",\s*\d+,\s*\d+,\s*\w+,\s*\w+,\s*(\d+),\s*(\d+),\s*\d+\s*\}',
                                         block(cr, "static const cm_fr_t cm_frt[] ="))]
        m = re.search(r'#define CM_AR_N (\d+)', cr)
        self.ar_n = int(m.group(1))
        self.w57 = [int(x) for x in re.search(r'cm_57w\[CM_AR_N\] = \{([^}]*)\}', cr).group(1).split(",")]
        self.h57 = [int(x) for x in re.search(r'cm_57h\[CM_AR_N\] = \{([^}]*)\}', cr).group(1).split(",")]
        self.ai13 = [int(x) for x in re.search(r'static const int\s+ai\[CM_AR_N\] = \{([^}]*)\}', cr).group(1).split(",")]
        self.as13 = re.findall(r'"([^"]+)"', re.search(r'static const char \* as\[CM_AR_N\] = \{([^}]*)\}', cr).group(1))
        self.og = [(m.group(1), int(m.group(2)), int(m.group(3))) for m in
                   re.finditer(r'\{\s*"([^"]+)",\s*\d+,\s*\d+,\s*(\d+),\s*(\d+),', block(cr, "static const cm_og_t cm_ogt[3] ="))]
        self.ogf = re.findall(r'\{\s*"([^"]+)",\s*\d+\s*\}', block(cr, "static const cm_ogf_t cm_ogft[3] ="))
        self.ar_ch = re.findall(r'"([^"]+)"', re.search(r'aspect_ratio_choices\[\] =\s*\{([^}]*)\}', ml).group(1))
        self.res_ch = re.findall(r'"([^"]+)"', re.search(r'#define\s+RESOLUTION_CHOICES_X\s+CHOICES\(([^)]*)\)', ml).group(1))
        # cm_mlv_set() rules used by mlv_for() - fail loudly if the C code changed
        for s in ('cm_pick(cm_raw_res, 11, "5796");', 'cm_pick(cm_raw_ar, 12, "3:2");', 'cm_pick(cm_raw_res, 4, "1920");',
                  'else if (cm_p33 == 1) cm_pick(cm_raw_ar, 10, "16:9"); else cm_pick(cm_raw_ar, 12, "3:2");',
                  'cm_pick(cm_raw_res, CM_P11.ri, CM_P11.rs);', 'cm_pick(cm_raw_ar, CM_P11.ai, CM_P11.as);',
                  'cm_pick(cm_raw_ar, ai[cm_ari()], as[cm_ari()]);',
                  'static int cm_ogc(void) { return (cm_mode == 3 && (cm_og & 1)) ? 1 : (cm_mode == 1 && (cm_og & 2)) ? 2 : 0; }'):
            need(cr, s, "crop_rec.c")
        for s in ('snprintf(\n                         config_preset_choices[config_preset_num], 12,',
                  '.name = "Custom modes",\n        .priv = &config_new_preset_index,\n        .min = 0,\n        .max = 9,'):
            need(cf, s, "src/config.c")
        need(read(top, "src/config.c"), "if( !new_config ) return;", "src/config.c module_config_parse")


def pick(choices, idx, val, what):
    """cm_pick(): writes idx only when choices[idx] == val, otherwise the mlv_lite value stays unchanged (= a silent bug)."""
    if not (0 <= idx < len(choices)) or choices[idx] != val:
        die("%s: cm_pick(%d, \"%s\") would be ignored by crop_rec (choices[%d] = %s)"
            % (what, idx, val, idx, choices[idx] if 0 <= idx < len(choices) else "out of range"))
    return idx


def mlv_for(s, name, k):
    mode = k["cm_mode"]
    if mode == 3 and k.get("cm_og", 0) & 1 or mode == 1 and k.get("cm_og", 0) & 2:
        return dict(res_x=pick(s.res_ch, 11, "5796", name), ar=pick(s.ar_ch, 12, "3:2", name))
    if mode == 1:
        a = k["cm_ar"]
        return dict(res_x=pick(s.res_ch, 11, "5796", name), ar=pick(s.ar_ch, s.ai13[a], s.as13[a], name))
    if mode == 2:
        row = [r for r in s.frt if r["id"] == k.get("cm_hfr", 0)][0]
        if row["cp7"]:
            die("%s: 45-59.94 rows need Canon 720p - not a 1080p preset" % name)
        return dict(res_x=pick(s.res_ch, 4, "1920", name),
                    ar=pick(s.ar_ch, 10, "16:9", name) if k.get("cm_p33", 0) == 1 else pick(s.ar_ch, 12, "3:2", name))
    if mode == 3:
        p = s.p11[k.get("cm_p11", 0)]
        return dict(res_x=pick(s.res_ch, p["ri"], p["rs"], name), ar=pick(s.ar_ch, p["ai"], p["as_"], name))
    die("%s: cm_mode %d has no preset rule" % (name, mode))


def describe(s, k):
    mode = k["cm_mode"]
    if mode == 3 and k.get("cm_og", 0) & 1:
        n, w, h = s.og[1]
        return "1x1 %s %dx%d @ %s fps" % (n, w, h, s.ogf[k.get("cm_ogfps", 2)])
    if mode == 1:
        a = k["cm_ar"]
        return "1x3 %s %dx%d (x3 = %d) @ 23.976" % (s.p13[k["cm_preset"]][0], s.w57[a], s.h57[a], 3 * s.w57[a])
    if mode == 2:
        row = [r for r in s.frt if r["id"] == k.get("cm_hfr", 0)][0]
        h = min(row["h"], 1080) if k.get("cm_p33", 0) == 1 else row["h"]
        return "3x3 1920x%d @ %s" % (h, row["lbl"])
    p = s.p11[k.get("cm_p11", 0)]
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
        if m == 3 and not 0 <= k.get("cm_p11", 0) < len(s.p11):
            die("%s: cm_p11 %d outside cm_p11t (%d rows)" % (name, k["cm_p11"], len(s.p11)))
        if m == 2 and k.get("cm_hfr", 0) not in [r["id"] for r in s.frt]:
            die("%s: cm_hfr %d is not a cm_frt id" % (name, k["cm_hfr"]))
        if "cm_fr" in k and k["cm_fr"] not in (2, 3, 4, 5) or "cm_35p" in k and k["cm_35p"] not in (0, 2, 3, 5):
            die("%s: Preview value would be normalised by cm_norm" % name)
        if k.get("cm_og", 0) and not 0 <= k.get("cm_ogfps", 2) < len(s.ogf):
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
        print("presets: check OK (%d presets, keys + tables + mlv_lite rules + names + LF)" % len(want))
        return 0
    if cmd == "table":
        for name, k, note in PRESETS:
            m = mlv_for(s, name, k)
            print("%-9s %-48s mlv %s / %-7s %s" % (name, describe(s, k), s.res_ch[m["res_x"]], s.ar_ch[m["ar"]], note))
        return 0
    die("unknown command " + cmd)


if __name__ == "__main__":
    sys.exit(main())
