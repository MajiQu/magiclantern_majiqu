#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check and package a staged 5D3 1.2.3 release (called by tools/release/build_release.sh).

Checks (any failure = exit 1, nothing is zipped):
  1. compiler: every module was compiled by exactly the expected gcc (.comment section); the core ELF, when
     available, contains the expected gcc and otherwise only compilers of the prebuilt newlib archives
     shipped in the platform directory (a gcc 12 core does not start on the camera);
  2. module set: exactly the release modules, never a development-kit module;
  3. symbols: every undefined global symbol of every module is exported by the core (5D3_123.sym) or by another
     module of the package (this replaces the python2 modules/checkdep.py step);
then writes MANIFEST.txt (md5, size, path) and a reproducible ZIP (sorted entries, fixed timestamps).
"""
import argparse
import glob
import hashlib
import os
import re
import subprocess
import sys
import time
import zipfile

FORBIDDEN = {'lvdbg', 'lvtest', 'cam_dump', 'usbdbg', 'adtg_gui', 'mlv_play'}   # bench is in the release since 27.11.2026 (off by default); adtg_gui: 1.77 MB module memory => ERR70


def readelf(*args):
    return subprocess.run(['arm-none-eabi-readelf'] + list(args), capture_output=True, text=True, check=True).stdout


def gcc_versions(path):
    return set(re.findall(r'GCC: \([^)]*\) ([0-9]+\.[0-9]+\.[0-9]+)', readelf('-p', '.comment', path)))


def symbols(path):
    """(defined global/weak names, undefined strong global names) of a relocatable module."""
    defined, undef = set(), set()
    for line in readelf('-sW', path).splitlines():
        f = line.split()
        if len(f) < 8 or not f[0].endswith(':') or f[4] not in ('GLOBAL', 'WEAK'):
            continue
        if f[6] == 'UND':
            if f[4] == 'GLOBAL':
                undef.add(f[7])
        else:
            defined.add(f[7])
    return defined, undef


def md5(path):
    with open(path, 'rb') as fh:
        return hashlib.md5(fh.read()).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--stage', required=True)
    ap.add_argument('--zip', required=True)
    ap.add_argument('--gcc', required=True)
    ap.add_argument('--platform', required=True)
    ap.add_argument('--core-elf', default='')
    ap.add_argument('--source', required=True)
    ap.add_argument('--modules', required=True)
    a = ap.parse_args()
    errors = []
    release = a.modules.split(',')
    moddir = os.path.join(a.stage, 'ML', 'modules')

    # 1. compiler
    for m in release:
        v = gcc_versions(os.path.join(moddir, m + '.mo'))
        if v != {a.gcc}:
            errors.append('%s.mo: compiled by gcc %s, expected only %s' % (m, ','.join(sorted(v)) or '?', a.gcc))
    if a.core_elf:
        prebuilt = set()
        # platform/*.a exist only after a core build (copies); a clean tree (e.g. --prebuilt packaging) has just the
        # tracked archives in src/libs - same newlib / dietlibc compilers (4.6.2 / 4.7.3, measured with readelf)
        for lib in glob.glob(os.path.join(a.platform, '*.a')) + glob.glob(os.path.join(a.source, 'src', 'libs', '*', '*.a')):
            prebuilt |= gcc_versions(lib)
        v = gcc_versions(a.core_elf)
        extra = v - {a.gcc} - prebuilt
        if a.gcc not in v or extra:
            errors.append('core: gcc %s (expected %s; allowed from prebuilt newlib: %s)'
                          % (','.join(sorted(v)), a.gcc, ','.join(sorted(prebuilt)) or '-'))
        else:
            print('core: gcc %s (+ prebuilt newlib %s)' % (a.gcc, ','.join(sorted(v - {a.gcc})) or '-'))
    else:
        print('core: compiler not checked (no ELF next to the prebuilt autoexec.bin)')

    # 2. module set
    present = sorted(os.path.splitext(f)[0] for f in os.listdir(moddir) if f.lower().endswith('.mo'))
    for m in present:
        if m.lower() in FORBIDDEN:
            errors.append('development / forbidden module in the package: %s.mo' % m)
        elif m not in release:
            errors.append('unexpected module in the package: %s.mo' % m)
    for m in release:
        if m not in present:
            errors.append('missing module: %s.mo' % m)

    # 3. symbols
    core = set()
    with open(os.path.join(moddir, '5D3_123.sym')) as fh:
        for line in fh:
            f = line.split()
            if len(f) == 2:
                core.add(f[1])
    exports = {m: symbols(os.path.join(moddir, m + '.mo'))[0] for m in present}
    for m in present:
        _, undef = symbols(os.path.join(moddir, m + '.mo'))
        others = set().union(*[e for k, e in exports.items() if k != m])
        missing = sorted(undef - core - others)
        from_mods = sorted(k for k, e in exports.items() if k != m and (undef - core) & e)
        if missing:
            errors.append('%s.mo: unresolved symbols %s' % (m, ', '.join(missing)))
        print('%-9s %8d B  gcc %-6s  needs core %3d sym%s' % (
            m, os.path.getsize(os.path.join(moddir, m + '.mo')), ','.join(sorted(gcc_versions(os.path.join(moddir, m + '.mo')))),
            len(undef & core), ('  + modules ' + ','.join(from_mods)) if from_mods else ''))

    if errors:
        for e in errors:
            print('ERROR: ' + e, file=sys.stderr)
        sys.exit(1)

    # MANIFEST
    files = []
    for root, dirs, names in os.walk(a.stage):
        dirs.sort()
        for n in sorted(names):
            p = os.path.join(root, n)
            r = os.path.relpath(p, a.stage)
            if r != 'MANIFEST.txt':
                files.append(r)
    files.sort()
    with open(os.path.join(a.stage, 'MANIFEST.txt'), 'w') as fh:
        for r in files:
            p = os.path.join(a.stage, r)
            fh.write('%s  %d  ./%s\n' % (md5(p), os.path.getsize(p), r.replace(os.sep, '/')))
    files.append('MANIFEST.txt')
    files.sort()

    # reproducible ZIP: entries sorted, timestamp = SOURCE_DATE_EPOCH or the commit time of the source tree
    epoch = os.environ.get('SOURCE_DATE_EPOCH')
    if not epoch:
        epoch = subprocess.run(['git', '-C', a.source, 'log', '-1', '--format=%ct'], capture_output=True, text=True).stdout.strip()
    stamp = time.gmtime(int(epoch)) if epoch else time.gmtime(315532800)
    date_time = (max(stamp.tm_year, 1980), stamp.tm_mon, stamp.tm_mday, stamp.tm_hour, stamp.tm_min, stamp.tm_sec)
    tmp = a.zip + '.tmp'
    with zipfile.ZipFile(tmp, 'w', zipfile.ZIP_DEFLATED) as z:
        for r in files:
            zi = zipfile.ZipInfo(r.replace(os.sep, '/'), date_time)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = 0o644 << 16
            with open(os.path.join(a.stage, r), 'rb') as fh:
                z.writestr(zi, fh.read())
    os.replace(tmp, a.zip)
    print('package: %s (%d files)' % (a.stage, len(files)))
    print('zip:     %s (%d B, md5 %s)' % (a.zip, os.path.getsize(a.zip), md5(a.zip)))


if __name__ == '__main__':
    main()
