#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# GPL v2 section 2(a): every file changed against the upstream base must be named in NOTICE
# (directly, or by its directory written with a trailing '/'). Run before a release:
#   tools/release/notice_check.sh [base=bdc4796a]      (NOTICE_EXCLUDE="dir1 dir2" skips paths not published)
set -euo pipefail
TOP=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BASE="${1:-bdc4796a}"
EX=(); for d in ${NOTICE_EXCLUDE:-}; do EX+=(":!$d"); done
# every whitespace/comma separated word of NOTICE; "lossless.c, .h" style pairs name the second file by its extension
declare -A WORD=()
while read -r w; do [ -n "$w" ] && WORD["$w"]=1; done < <(tr -s ' \t,()' '\n\n\n\n\n' < "$TOP/NOTICE")
listed() {   # $1 = path; 0 when NOTICE names the file (as a word, or "x.c, .h" pair) or a parent directory as "dir/"
  local p="$1"
  [ -n "${WORD[$p]:-}" ] && return 0
  [ -n "${WORD[.${p##*.}]:-}" ] && [ -n "${WORD[${p%.*}.c]:-}" ] && return 0
  while p=$(dirname "$p"); [ "$p" != . ] && [ "$p" != / ]; do [ -n "${WORD[$p/]:-}" ] && return 0; done
  return 1
}
missing=0
# committed changes against the base + changes not committed yet (the check usually runs before the release commit)
while read -r f; do
  [ -z "$f" ] || [ "$f" = NOTICE ] && continue
  listed "$f" || { echo "not in NOTICE: $f"; missing=$((missing + 1)); }
done < <( { git -C "$TOP" diff --name-only "$BASE" HEAD -- . "${EX[@]}"
            git -C "$TOP" status --porcelain --untracked-files=all -- . "${EX[@]}" | cut -c4-; } | sort -u)
if [ $missing = 0 ]; then echo "NOTICE: all files changed against $BASE are listed"; else echo "NOTICE: $missing file(s) missing" >&2; exit 1; fi
