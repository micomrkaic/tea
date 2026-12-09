#!/bin/sh
# check_wasm_artifacts.sh — the wasm engines are COMMITTED build
# artifacts, so the failure mode to guard is "the committed binary does
# not match the source tree": a stale engine, a stale version stamp on
# the page, or web/ and docs/ (what Pages serves) drifting apart.
# Needs only node; no emscripten.  Run from the repo root.
set -eu
V=$(cat VERSION)
for d in docs docs/decaf; do
  E=$(node -e "delete globalThis.fetch; const fs=require('fs'); require('./$d/tea.js')({wasmBinary:fs.readFileSync('./$d/tea.wasm'),print(){},printErr(){}}).then(m=>{console.log(m.UTF8ToString(m._tea_web_version())); process.exit(0)})")
  [ "$E" = "$V" ] || { echo "FAIL: $d engine is $E, VERSION is $V"; exit 1; }
  grep -q "TEAVER-->$V<" "$d/index.html" || { echo "FAIL: $d/index.html stamp is not $V"; exit 1; }
done
for f in index.html tea.js tea.wasm; do
  cmp -s "web/$f" "docs/$f" || { echo "FAIL: web/$f and docs/$f differ"; exit 1; }
  cmp -s "web/decaf/$f" "docs/decaf/$f" || { echo "FAIL: web/decaf/$f and docs/decaf/$f differ"; exit 1; }
done
echo "wasm artifacts consistent at $V"
