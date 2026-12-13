#!/bin/sh
# graph export FILE.png: made by rsvg-convert or inkscape when one is
# installed (v1.6.99); with neither, FILE.svg and a warning (v1.6.100).
# usage: tests/png_export.sh ./tea
TEA=${1:-./tea}
case "$TEA" in /*) ;; *) TEA="$(pwd)/$TEA" ;; esac
D=$(mktemp -d /tmp/tea-png-test-XXXXXX) || exit 1
trap 'rm -rf "$D"' EXIT
cat > "$D/p.do" <<DO
sysuse grunfeld, clear
quietly scatter invest value
graph export $D/a.png, replace
graph export $D/b.png, replace width(900)
DO
fail=0
if command -v rsvg-convert >/dev/null 2>&1 || command -v inkscape >/dev/null 2>&1; then
    "$TEA" "$D/p.do" > "$D/out.txt" 2>&1 || { echo "png export test: FAIL (tea returned an error)"; cat "$D/out.txt"; exit 1; }
    for f in a b; do
        sig=$(head -c 4 "$D/$f.png" 2>/dev/null | od -An -c | tr -d ' \n')
        [ "$sig" = '211PNG' ] || { echo "png export test: FAIL ($f.png is not a PNG file)"; fail=1; }
    done
    # width(900): bytes 17-20 of the file are the width, big-endian
    w=$(od -An -j16 -N4 -tu1 "$D/b.png" | awk '{print $1*16777216+$2*65536+$3*256+$4}')
    [ "$w" = 900 ] || { echo "png export test: FAIL (width(900) gave a picture $w wide)"; fail=1; }
    grep -q 'written in PNG format, by ' "$D/out.txt" || { echo "png export test: FAIL (no message)"; fail=1; }
    with="a converter is installed: PNG files made"
else
    with="no converter installed"
fi
# with neither program in reach: the SVG is written under the same name,
# a warning says so, and the do-file goes on (rc 0)
rm -f "$D/a.png" "$D/b.png" "$D/a.svg" "$D/b.svg"
PATH=/nonexistent "$TEA" "$D/p.do" > "$D/none.txt" 2>&1; rc=$?
[ $rc = 0 ] || { echo "png export test: FAIL (without a converter tea ended with rc $rc)"; cat "$D/none.txt"; fail=1; }
grep -q 'rsvg-convert or by inkscape, and neither is installed' "$D/none.txt" || { echo "png export test: FAIL (no warning naming the converters)"; cat "$D/none.txt"; fail=1; }
grep -q 'written as SVG instead: .*a\.svg' "$D/none.txt" || { echo "png export test: FAIL (the warning does not name the SVG)"; fail=1; }
[ ! -e "$D/a.png" ] || { echo "png export test: FAIL (a .png was written without a converter)"; fail=1; }
head -c 4 "$D/a.svg" 2>/dev/null | grep -q '<svg' || { echo "png export test: FAIL (a.svg is not there)"; fail=1; }
ls /tmp/tea-graph-* >/dev/null 2>&1 && { echo "png export test: FAIL (a temporary file was left in /tmp)"; fail=1; }
[ $fail = 0 ] && echo "png export test: PASS ($with; without one, the SVG and a warning)"
exit $fail
