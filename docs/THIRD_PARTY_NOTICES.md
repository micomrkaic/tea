# Third-party notices

tea's own source is GPL-3.0-or-later (`LICENSE`, `LICENSE_NOTICE.md`).
This file lists the third-party software that tea links against or
ships, and where each licence text is kept.  The full texts are in
`licenses/`.

## Shipped in this repository

These are distributed by the project itself: compiled into the browser
build (`web/tea.wasm`, `web/tea.js`, and the copies under `docs/` that
GitHub Pages serves) or checked in as files.

| Component | Where it ends up | Licence | Text |
|-----------|------------------|---------|------|
| ReadStat (Evan Miller and contributors) | linked into `tea.wasm`: `.dta` reading and writing | MIT | `licenses/ReadStat-LICENSE.txt` |
| CLAPACK and reference BLAS (University of Tennessee and others) | linked into `tea.wasm`: linear algebra | BSD-style | `licenses/CLAPACK-COPYING.txt` |
| libf2c (AT&T, Lucent Technologies, Bellcore) | linked into `tea.wasm`: runtime for CLAPACK | permissive notice | `licenses/libf2c-Notice.txt` |
| GNU Scientific Library (GSL) | linked into `tea.wasm`: distribution functions | GPL-3.0-or-later | `LICENSE` (same licence as tea) |
| zlib (Jean-loup Gailly, Mark Adler) | linked into `tea.wasm`: decompression for `.xlsx` import; required by ReadStat | zlib | `licenses/zlib-LICENSE.txt` |
| Emscripten runtime and system libraries | `tea.js` glue code and the C library inside `tea.wasm` | MIT / University of Illinois-NCSA | `licenses/emscripten-LICENSE.txt` |
| xterm.js and its fit addon | `web/xterm.min.js`, `web/xterm.min.css`, `web/xterm-addon-fit.js` | MIT | `licenses/xterm.js-LICENSE.txt` |

Emscripten's system libraries include musl libc and compiler-rt, each
under its own permissive licence; those texts ship with Emscripten and
are referenced from its licence file.

## Linked at build time, not shipped

A native build links the following from the system.  The project
distributes source only, so these libraries are not redistributed
here; anyone who distributes a native binary takes on their terms.

| Component | Used for | Licence |
|-----------|----------|---------|
| OpenBLAS, LAPACKE | linear algebra in `tea` and `tea-qt` | BSD-3-Clause |
| GNU Scientific Library | distribution functions | GPL-3.0-or-later |
| GNU Readline | line editing in the REPL | GPL-3.0-or-later |
| ReadStat | `.dta` reading and writing | MIT |
| zlib | compression | zlib |
| Qt 6 (Widgets, Svg) | `tea-qt` only | LGPL-3.0 (open-source edition) |

## Data

The bundled datasets are not software and carry their own terms and
required citations; see `data/SOURCES.md`.
