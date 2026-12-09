#!/bin/sh
# check_vintage.sh — the bundled WEO's vintage is named in several docs
# and pages.  After a refresh they must all agree with the dataset
# registry (tools/gen_sysdata.py); a stale "April 2026" next to October
# data is the failure this catches.  Text may wrap between the month and
# the year, so files are compared with newlines folded to spaces.
# COMPATIBILITY.md and KNOWN_BUGS.md are release history and are exempt.
set -eu
CUR=$(sed -n 's/.*World Economic Outlook, \([A-Z][a-z]* 20[0-9][0-9]\).*/\1/p' tools/gen_sysdata.py | head -1)
[ -n "$CUR" ] || { echo "check_vintage: cannot read the vintage from tools/gen_sysdata.py"; exit 1; }
CM=${CUR% *}; CY=${CUR#* }
bad=0
for f in README.md STATA-QUICKSTART.md data/SOURCES.md manual/manual.md \
         manual/titlepage.tex tea-manual.md web/index.html web/decaf/index.html \
         docs/index.html docs/decaf/index.html docs/STATA-QUICKSTART.md \
         docs/tea-manual.md tests/regression/*.do tests/regression/*.expected; do
  [ -f "$f" ] || continue
  hits=$(tr '\n' ' ' < "$f" | grep -oE '(April|October)[- ]+20[0-9]{2}' | sort -u | tr -s ' -' '  ' || true)
  [ -n "$hits" ] || continue
  echo "$hits" | while read -r m y; do
    [ "$m" = "$CM" ] && [ "$y" = "$CY" ] && continue
    echo "STALE: $f names $m $y (bundled WEO is $CUR)"
  done | grep . && bad=1 || true
done
[ "$bad" = 0 ] || { echo "check_vintage: update the lines above (see tools/curate_weo.py)"; exit 1; }
echo "WEO vintage consistent: $CUR"
