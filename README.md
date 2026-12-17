<p align="center">
  <img src="assets/tea_logo.jpg" alt="tea — data prep, brewed cleanly" width="360"/>
</p>

# tea — tiny econometric assistant

[![ci](https://github.com/micomrkaic/tea/actions/workflows/ci.yml/badge.svg)](https://github.com/micomrkaic/tea/actions/workflows/ci.yml)

*Data prep, brewed cleanly.*

A small C17 program for the slice of Stata applied economists use daily:
import, clean, define variables, reshape and merge — then estimate, with the
standard cross-section, panel and time-series estimators, and plot.
Interactive REPL plus batch do-files for repeatability. Deliberately *not* pandas — the syntax is inspired by
Stata's, and tea follows Stata's documented conventions for missing values,
`by:`, time-series operators and factor variables.

> **Notices.**  tea is an independent open-source project.  It is not
> affiliated with, endorsed by, or sponsored by StataCorp LLC.  *Stata* is
> a registered trademark of StataCorp LLC and is used here only to describe
> what tea is modelled on.  tea contains no StataCorp code or
> documentation.  Statements in this repository about how Stata behaves
> are the author's reading of its published documentation and observed
> behaviour; they are not made, reviewed or certified by StataCorp, and
> tea is not certified as compatible with any Stata release.
>
> The bundled `weo` dataset is IMF data, redistributed under the IMF's
> data terms (see `data/SOURCES.md`).  Bundling it does not imply
> endorsement of tea by the International Monetary Fund.
>
> tea comes with **no warranty** (GPLv3 §§15–16).  Check any result that
> matters against an independent source.

## What tea does

**Data manipulation**:

| Area                    | What works |
|-------------------------|------------|
| File I/O                | `.dta` (Stata-native, full round-trip of types, formats, var labels, value labels), `.tea` (native binary), `.csv`/`.tsv` (RFC 4180 quoting), `.xlsx` (native reader, no external tools), `.ods` (via LibreOffice/ssconvert when installed) |
| Variable creation       | `generate`, `replace` (with `by:`, `if`, `in`), `egen` (mean/sum/total/count/min/max/sd/group/rowtotal/rowmean/...) |
| Type conversion         | `encode`, `decode`, `destring`, `tostring`, `recode` |
| Reshape & merge         | `reshape long|wide` (in-place), `merge 1:1|m:1|1:m` (m:m rejected), `collapse` |
| Calendar                | `mdy`, `ym`, `yq`, `yw`, `yh`, `dofm`/`mofd`/..., `%td`/`%tm`/`%tq`/`%tw`/`%th`/`%ty` formats, `date(...)` parser |
| Macros & control flow   | `` `local' `` and `$global`, `r()` and `e()` references, `foreach`, `forvalues`, `if`/`else`, `capture`, `quietly` |
| Time-series ops         | `L.x`, `F.x`, `D.x`, `S.x` with `(1/3)` ranges; gap-aware via `tsset` |
| Factor variables        | `i.var`, `ib<n>.var`, `c.var`, `#` and `##` interactions across estimators |

**Estimators** (`help CMD` gives each one's exact syntax and options):

| Command                 | Notes |
|-------------------------|-------|
| `regress`               | OLS with HC1 robust, CR1 cluster, weights (fw/aw/pw/iw) |
| `xtreg, fe`             | Fixed effects (within transform), with all vce options |
| `xtreg, re`             | Random effects (Swamy-Arora FGLS) |
| `xtreg, be`             | Between effects (regression on panel means) |
| `hausman`               | After running both fe and re |
| `logit` / `probit`      | Newton-Raphson MLE on a reusable driver |
| `poisson`               | Same MLE driver |
| `ivregress 2sls`        | Two-stage least squares with first-stage F diagnostic |
| `areg`                  | OLS with one absorbed fixed effect, `absorb(v)` |
| `xtabond`               | Arellano-Bond dynamic-panel GMM (`twostep`, `robust`) |
| `xtivreg`               | Panel IV: random effects (G2SLS, EC2SLS) and fixed effects |
| `newey`                 | OLS with Newey-West (HAC) standard errors |
| `arima`                 | ARIMA/ARMAX with `sarima()` seasonal terms; exact ML via the Kalman filter |
| `var`, `vargranger`, `irf` | Reduced-form VAR, Granger Wald tests, impulse responses |
| `lpirf`                 | Local-projection impulse responses |
| `vecrank`               | Johansen trace test |
| `dfuller`, `pperron`    | Unit-root tests |
| `ucm`, `sspace`, `dfactor` | Unobserved components, linear state-space models, dynamic factors |
| `tsfilter`              | HP, Baxter-King and Hamilton filters |
| `ttest`, `correlate`, `pwcorr` | t tests and correlation matrices |

**Post-estimation**:

| Command                 | Notes |
|-------------------------|-------|
| `predict`               | xb, residuals, panel u/e for xtreg; Pr() and xb for logit/probit |
| `margins`               | AME and MEM with delta-method SEs (`dydx(*|varlist) [atmeans]`) |
| `test`, `lincom`        | Linear hypothesis testing |
| `_b[name]`, `_se[name]` | Coefficient and SE macros |
| `estimates store/restore/dir/drop/table` | Named saved estimates ledger |
| `estout`                | Publication-ready LaTeX/markdown/plain tables with stars and fit stats |
| `outreg2`               | Regression-table exporter (tab-separated; with `excel`, also the XML spreadsheet outreg2 writes) |

**Graphics** (native SVG renderer, no gnuplot or graphics library):

| Command                 | Notes |
|-------------------------|-------|
| `scatter`, `line`, `tsline`, `histogram`, `kdensity` | Single plots with the options of `twoway`, several y variables, `if`/`in`, `by()` panels |
| `twoway`                | Overlays of `scatter`, `line`, `connected`, `area`, `bar`, `histogram`, `kdensity`, `lowess`, `lfit`, `qfit` |
| `graph bar`, `graph hbar` | Bars of a statistic by category: `over()`, `asyvars`, `stack`, `percentages` |
| `graph box`             | Grouped box plots with `over()` |
| `graph combine`         | Compose named graphs into one figure |

**Reproducibility & I/O**:

`log using FILE` for session capture (commands + output), `set seed N` plus
`runiform()`/`rnormal()` for reproducible Monte Carlo, `shell` for arbitrary
shell commands, `do FILENAME` to source nested do-files, `--strict-stata` flag
to enforce Stata-only syntax.

## When to leave tea (escape hatches)

tea covers the data-prep-to-estimate loop and the estimators above.  For
more specialized work, escape to:

| Need                    | Use                                          |
|-------------------------|----------------------------------------------|
| GARCH / EGARCH / TGARCH | Python's `arch` package, or R `rugarch`     |
| Tobit, quantile, ordered / multinomial models | R, or Python's `statsmodels` |
| Bayesian inference      | PyMC, Stan (via `rstan`/`cmdstanpy`)         |
| Mixed-effects models    | R's `lme4`, Python's `statsmodels.MixedLM`   |
| Survival analysis       | R's `survival`, Python's `lifelines`         |
| Machine learning        | `scikit-learn`, `xgboost`, `lightgbm`        |
| Network / graph models  | `networkx`, R's `igraph`                     |
| Spatial econometrics    | R's `spdep`, Python's `pysal`                |
| Plots beyond `twoway` / `graph box` | `export delimited` and plot in Python/R, or pipe to `gnuplot` |

The `shell` command makes the bridge frictionless: write a Python or R
script that reads your `export delimited` output, and call it from a
tea do-file with `shell python myscript.py`.  Pull the results back via
another `import delimited`.

## Stata cheat sheet (what carries over, what doesn't)

**Follows Stata's conventions**: command syntax, missing-value algebra
(including the `if x > 5` footgun that includes missing), value labels,
`by:`/`bysort:`, `if`/`in`, weights, varlists with `*`/`?` and ranges,
factor variables, TS ops.

**Tea-specific differences** (call them out):
- `m:m` merge is rejected (design choice — it's almost never what you want).
- `xtreg, be` uses simple OLS on panel means (no T_i weighting variant).
- Graphs are SVG files, not `.gph`.  There is no `graph export`; write a
  graph to a file with `saving(name.svg)`.
- Not implemented: `append`, `while`, `program define` / ado-files, `mata`,
  `svy:`, `mixed`, general `gmm`.  The full list is in `COMPATIBILITY.md`.

## Updating

```
git pull && make && make test
```

Releases are tagged `vX.Y.Z` on `master`; the browser editions are
served from `docs/` on the same branch, so a merged release updates the
web pages as well.  `tools/update.sh path/to/tea-vX.Y.Z.tar.gz` still
deploys a release tarball over a checkout (it syncs with `origin`
first and refuses a diverged tree).

## Coming from Stata?

Read `STATA-QUICKSTART.md` / `STATA-QUICKSTART.pdf` — a four-page tour
that uses your existing Stata knowledge to get you running panel
regressions on the bundled IMF World Economic Outlook in about a
minute, in your browser, with nothing installed.  Rebuild the PDF with
`make quickstart`.

## Manual

The user guide and command reference: `tea-manual.md` (single-file
Markdown) and `tea-manual.pdf`.  The master source lives in `manual/`;
the command-reference appendix is generated from the binary itself by
`tools/gen_cmdref.sh`, so it cannot drift from the implementation.
Rebuild both with `make manual` (requires pandoc + texlive).

## License

GPLv3 or later.  See `LICENSE` at the repository root for the full text.
Per-file copyright headers identify the upstream authors.

- **Third-party software.**  The browser build statically links
  ReadStat, CLAPACK/BLAS with libf2c, GSL and zlib, is compiled with
  Emscripten, and ships xterm.js.  Their licences and copyright notices
  are in `THIRD_PARTY_NOTICES.md` and `licenses/`.
- **Bundled data.**  Provenance, licences and required citations are in
  `data/SOURCES.md`.  The WEO data: Source: International Monetary Fund,
  World Economic Outlook Database, October 2026,
  <https://data.imf.org/Datasets/WEO>.  It has been transformed for
  bundling: annual series only, reshaped to a long panel, variable
  names lower-cased, values rounded to three decimals.  If you pass
  the data on, the IMF's terms
  (<https://www.imf.org/en/about/copyright-and-terms>) go with it.

## Build & run

```
make                  # produces ./tea
./tea tests/demo.do   # batch: run a do-file
./tea                 # interactive REPL  (type 'help' or Ctrl-D)
make test             # build + run the full regression suite
make smoke            # quick sanity: build + run the demo

make both             # ./tea and ./tea-decaf (data-management tier)
make gui              # ./tea-qt desktop GUI  (needs Qt6; see GUI.md)
make gate             # every native gate: both suites, decaf leak
                      # check, embed + pager gates, GUI smoke
```

### Install / uninstall

```
make install          # user-local, no sudo: ~/.local/bin
make uninstall
make install PREFIX=/usr/local    # system-wide instead
```

`make install` builds `tea-qt` too when Qt6 is installed, and places
`tea` (plus `tea-qt`, and `tea-decaf` when built) in `$PREFIX/bin`, the manual page in `$PREFIX/share/man/man1` (`man
tea` works immediately when `~/.local/bin` is on your `PATH` — man-db
derives its search path from `PATH`), and the PDF manual plus the
compatibility/tier docs in `$PREFIX/share/doc/tea`.

tea is a **self-contained binary**: the bundled practice datasets
(`sysuse dir`) and all help text are compiled in, so the installed
binary runs correctly from any directory — there are no runtime asset
files to locate, and nothing breaks when you start it outside the
source tree.

### Editions & frontends

One source tree, several faces:

- **tea** — the full CLI: data management plus the econometrics tier.
- **decaf tea** (`make decaf`) — data management only, no estimation,
  no LAPACK in the link; the institutional build.  See `DECAF.md`.
- **tea-qt** (`make gui`) — native Qt6 desktop shell: terminal-style
  console with readline-style editing, data browser, do-file editor,
  plots; light and dark themes.  See `GUI.md`.
- **the browser** — full tea at
  <https://micomrkaic.github.io/tea/> and decaf at
  <https://micomrkaic.github.io/tea/decaf/>, both running entirely
  client-side (WebAssembly); nothing to install.

### Command-line options

```
tea [options] [do-file]      # do-file of '-' reads from stdin

  --strict-stata      reject tea-only extensions (default)
  --tea-extensions    allow tea-only extensions
  -q, --quiet         suppress the startup banner
  --version, -v       print version and exit (-version too)
  --help, -h          print usage and exit (-help too)
```

After `make install`, `man tea` has the same information.

Tea is **strict-Stata by default**: do-files that use tea-only features
are rejected.  The aim is that a do-file tea accepts also runs in Stata;
that is a design goal, not a guarantee, and it has not been certified
against any Stata release.  See `COMPATIBILITY.md` for the conventions
and the (short) list of currently-gated extensions.

### Supported file formats

| Extension | Read | Write | Notes                                          |
|-----------|------|-------|------------------------------------------------|
| `.dta`    | yes  | yes   | Stata format; readstat-backed; default format. |
| `.tea`    | yes  | yes   | Native tea binary; fast internal exchange.     |
| `.csv`    | yes  | yes   | Comma-separated; via `import`/`export`.        |
| `.tsv`    | yes  | yes   | Tab-separated; via `import`/`export`.          |
| `.xlsx`   | yes  | no    | via `import excel`; native reader, no external tools. |
| `.ods`    | yes  | no    | via `import ods`; LibreOffice/ssconvert when installed. |

`use foo` and `save foo` without an extension default to `.dta`
(Stata's file format).  Use explicit `.tea` if you want the native format.
On read, every Stata storage type (byte/int/long/float/double, str#/strL)
is upcast to tea's internal double + string representation; on write,
numeric columns are compressed per-column to the smallest storage
type that holds their values.

### Dependencies

- A C17 compiler (`gcc` 8+ or `clang` 7+).
- `libm` (always present).
- **`libreadline`** — line editing, history, tab completion in the REPL.
- **`libopenblas`** + **`liblapacke`** — linear algebra for the estimation
  tier (`tea-decaf` links neither).
- **`libgsl`** — distributions (t, F, chi²) for p-values and CIs.
- **`libreadstat`** — Stata `.dta` (and SAS/SPSS) file I/O for `use`/`save`.
  The MIT-licensed C library by Evan Miller, also used under the hood by
  R's `haven` and Python's `pyreadstat`.

Install on **Debian/Ubuntu**:

```sh
apt install libreadline-dev libopenblas-dev liblapacke-dev libgsl-dev libreadstat-dev
```

On **macOS** (Homebrew):

```sh
brew install readline openblas lapack gsl && make deps-readstat
```

Run `make check-deps` after installing to verify every required header is
reachable.  If any dep is missing, that target reports exactly which one
and the install command to use.

The build is warning-clean under `-Wall -Wextra` (two style/false-positive
categories suppressed with documented `-Wno-` flags) and runs clean under
AddressSanitizer + UBSan on the full demo (no errors, leaks, or UB).

### REPL features

History is persistent at `~/.tea_history` (capped at 2000 lines).  Long
output pages with `set more on` (space = next page, Enter = next line,
q = abort the rest).  Tab
completes command names at the start of a line and variable names in the
active frame elsewhere.  Use `help` to list commands, `help CMD` for one's
syntax.

## Architecture (dependency order)

The source is modular; each layer is independently testable before the next
sits on it.

- `value.h` — the scalar/missing model. Numeric cells are a single `double`;
  missing values (`.`, `.a`..`.z`) are encoded as quiet NaNs carrying a 0..26
  code. The module implements three rules of Stata's missing-value model: missing sorts after
  every real number (`. < .a < ... < .z`); any arithmetic operand missing makes
  the result `.`; comparisons treat missing as +infinity-with-code.
- `dataset.{h,c}` — typed columnar store, multiple frames, per-frame sort state
  and panel (tsset) state.
- `lex.{h,c}` — one tokenizer shared by the command and expression parsers.
- `expr.h` + `parse.c` — recursive-descent parser with Stata operator
  precedence; parses TS operators (`L. D. F. S.`, with `#` orders), variable
  subscripts, and function calls into an AST.
- `eval.c` — the evaluator: `_n`/`_N`, group-relative subscripts, gap-aware TS
  operators (resolved through a lazily-built (panel,time)→row index), the full
  missing/string algebra, and the function library including the calendar
  suite.
- `cmd.{h,c}` — command layer: varlist sugar (`a-b`, `v*`, `_all`), the
  `if`/`in`/`,options` split, the physical stable multi-key sort, contiguous
  by-group construction, and dispatch.
- `commands.c` — the command implementations and the dispatch table.
- `estimates.{h,c}` — the workspace-level `Estimates` struct every
  estimator fills and every post-estimation command (`test`, `predict`,
  `lincom`, `margins`, `estout`) reads, without knowing what produced it.
- `regress.c`, `mle.c`, `panel2.c`, `vce.c`, `arima.c`, `kalman.c`,
  `sspace.c`, `dfactor.c`, `tsinfer.c` — the estimation tier, compiled out
  of `tea-decaf`.  `linalg.h` is the thin shim over LAPACKE (native) or
  reference CLAPACK (WebAssembly).
- `plot.c`, `graph.c` — the SVG renderer and the `twoway`/`graph` layer.
- `dta.c`, `xlsx.c` — Stata `.dta` I/O (via readstat) and the native
  `.xlsx` reader.
- `sysdata.c` — the bundled datasets, generated by `tools/gen_sysdata.py`.
- `interp.{h,c}` — macros (`` `local' ``, `$global`, `r()`), `=exp`
  evaluation, control flow (`foreach`/`forvalues`/`if`-`else`/`capture`/
  `quietly`), comment handling (`* // /* */ ///`), and the do-file/REPL driver.
- `tea_embed.{h,c}` — the neutral embedding API (init, exec, run a
  do-file, completion, interrupt, frame accessors) that the Qt GUI is
  built on.
- `main.c` — entry point.

## Semantics decisions (locked)

- Storage collapses to `double` + string only (byte/int/long/float/double are
  cosmetic). Full Stata missing algebra, including the intentional footgun:
  `if x > 5` *includes* missing because missing sorts above every number.
- Multiple frames, each with its own sort and panel state.
- `tsset`/`xtset` with gap-aware `L./D./F./S.` resolving against panel+time.
  Order-breaking commands (sort, drop, merge, a `replace` on a sort key)
  invalidate the sort and the panel settings.
- `by:` is faithful — it errors if the data isn't sorted; `bysort` sorts
  first. `by g (s):` groups by `g` and sorts within by `s`.
- `reshape` is in-place only (`preserve` or `frame copy` first to keep
  the original). `merge` supports 1:1, m:1 and 1:m — m:m is deliberately
  excluded as a footgun.
- C17, no novelties — toolchain stability over newer-standard ergonomics.
- **Backend-independent output.** The same do-file produces
  byte-identical output on every machine, BLAS library, and CPU.  To make
  that true, quantities that are *mathematical zeros* are displayed as
  exactly 0 rather than as floating-point noise, which differs across
  numerical backends.  Concretely, when a regression is a perfect fit
  (residual SS below 1e-12 of total SS), tea snaps the residual SS, the
  residual vector, the SEs, and any coefficient below 1e-8 of the largest
  (the unique exact solution's true zeros) to exactly 0; the model F is
  reported as `inf` with p = 0.0000.  The same relative-tolerance snapping
  applies to `sigma_u` when panel intercepts are identical and to the
  `hausman` difference matrix when FE and RE agree to machine precision.
  This changes *display of degenerate cases only* — normal estimation
  results are untouched to the last bit.  We consider "identical results
  everywhere" a core promise for reproducible research; the tradeoff is
  that raw sub-epsilon values (e.g. a coefficient of `-5.8e-15` in an
  exact fit) are not shown.  If a computed quantity is genuinely tiny
  rather than a mathematical zero, the relative thresholds leave it alone.
  Verified by running the full regression suite under two maximally
  different backends (gcc + OpenBLAS natively; clang + reference
  CLAPACK/BLAS + musl under WebAssembly) with byte-identical output.

## Data-management details

- **Core commands**: import/export delimited, use/save, clear, set obs;
  generate/replace (with type tokens, `by:`, `if`/`in`), egen
  (mean/sum/total/count/min/max/sd/median/rank/pctile/group/rowtotal/
  rowmean, `by()`), drop/keep/rename/order/label/format;
  describe/list/count/summarize (sets `r()`)/tabulate (one- and
  two-way)/tabstat/codebook; sort/gsort; tsset/xtset; collapse; frames;
  `preserve`/`restore`; macros and loops; `display` with mixed strings
  and expressions.
- **`merge 1:1 | m:1 | 1:m keyvars using FILE`** with `_merge` (1/2/3),
  and options `nogenerate`, `generate(name)`, `keep(master match using |
  1 2 3)`, `assert(...)`, `keepusing(varlist)`, `update`, `update
  replace`.  `m:m` is rejected by design with an explanatory message.
  The `using` file may be `.dta`, `.tea`, or `.csv`/`.tsv`.  Output is
  a match table: unmatched rows from each side, and matched rows.
- **`reshape long | wide stub[s], i(idvars) j(jvar) [string]`**,
  in-place.  Numeric `j` levels are auto-discovered; string `j()` works
  in both directions.  Lossless on a wide↔long round trip, missing
  values preserved.
- **Value labels**: `label define name # "txt" ...`, `label values varlist
  name` (or `.` to clear), `label list`. Labels render in `list`,
  `tabulate`, `export`, and `codebook`.
- **`recode`**: rules `(1/3 = 1)`, `(7 = .)`, `(missing = 9)`,
  `(nonmissing = 1)`, `(else = .)`; in-place or `, gen(newvar)`.
- **Weights**: `[fw=exp]` / `[aw=exp]` / `[pw=exp]` / `[iw=exp]` on
  `summarize`, `count` (fw), `tabulate`, and `collapse`. Frequency weights
  use `Σw` as N with a `Σw−1` variance denominator; analytic/probability
  weights report n and normalize so the weighted variance uses `n−1`.
- **Calendar**: `ym yq yh yw mdy` constructors, `%tm %tq %td %tw %th %ty`
  display formats, `dofm`/`mofd`-type converters, the `date()` parser,
  and the `t*()` literal-date constructors `td(15jan2020)` /
  `td(2020-01-15)`, `tm(2020m3)`, `tq(2020q4)`, `tw(2020w5)`,
  `th(2020h1)`, `ty(2020)`.
- **Frames**: `frame copy old new [, replace]`, `frame rename old new`,
  `frame put varlist, into(name)`, `frame drop`.
- **Spreadsheets**: `import excel FILE [, sheet(name) cellrange()
  firstrow]` reads `.xlsx` natively; `import ods` shells out to
  LibreOffice or `ssconvert`, and errors out cleanly if neither is on
  `$PATH`.

## Shell and do-file details

- **Shell escape**: `! cmd` (start of line) or `shell cmd` runs the command
  through `$SHELL -c`, returning its exit code in `_rc`.
- **`assert exp [if]`**: fails loud with `rc=9` if the expression is false
  for any selected observation.  Aborts do-files; in the REPL it prints
  and lets you continue.
- **`#delimit ;`** / **`#delimit cr`**: switch statement terminator between
  semicolon and newline, so long commands can span lines without `///`.
- **`log using FILE [, replace append]`** / **`log close`** — writes both
  each command (with a `. ` prefix) and its output.
- **`use` and `import` require `, clear`** if data is in memory (rc=4).
- **Line-annotated errors** in do-file mode: errors print as
  `line N: ...` and aborts include the line number and `rc`, e.g.
  `do-file aborted at line 4 (rc=110)`.
- **Context-aware tab completion** in the REPL: command names at the
  start of a line and as the argument of `help`; filenames after
  `using`, `cd`, `save`, `use`, `log using`, and `!`; variable names of
  the current frame everywhere else.
- **File-system commands**: `pwd`, `cd [DIR]`, `dir`/`ls [pattern]`,
  `mkdir DIR`, `rmdir DIR`, `erase`/`rm FILE`, `copy SRC DST [, replace]`.

## Plots, browser, embedding, bundled data

- **SVG plotting, no dependencies**: `scatter`, `line`, `tsline`,
  `histogram` (`hist`), `kdensity` with `[if]`/`[in]` and the options of
  `twoway` (colors, markers, titles, legend, reference lines, axis
  labels); `twoway` overlays with bars, areas, `lowess`, `lfit`, `qfit`;
  `by()` panels; `graph bar`, `graph hbar`, `graph box` and
  `graph combine` on the same engine.  A self-contained renderer
  (`src/graph.c`) writes publication-grade vector SVG — no gnuplot, no
  graphics library.  In the REPL, plots open in the OS viewer; in
  do-files they only write files, so batch runs stay deterministic.
  Golden-SVG regression test included.
- **WebAssembly build** (`make wasm`): tea runs entirely in the browser —
  REPL via xterm.js, `.dta`/`.csv` upload into an in-memory filesystem,
  plots rendered inline, exports downloadable.  Backed by reference
  CLAPACK/BLAS through a thin `linalg.h` shim; readline stubbed out.  The
  full regression suite runs inside the WASM module
  (`web/run_wasm_tests.cjs`) and must match the native output byte for
  byte; CI runs it on every push.  The static bundle in `docs/` is what
  GitHub Pages serves.  Toolchain notes: `WASM_NOTES.md`.
- **Push-mode session API**: the REPL loop is a state machine
  (`TeaSession` in `interp.h`) fed one line at a time — same semantics
  (`#delimit ;`, `///`, `{}` blocks) — which is what the event-driven
  front-ends sit on.
- **Backend-independent output**: see "Semantics decisions" above.  The
  suite passes byte-identically under gcc+OpenBLAS and clang+reference-BLAS.
- **Bundled practice datasets** (`sysuse`): seven serious datasets are
  embedded in the binary itself — `weo` (the full IMF World Economic
  Outlook database, October 2026 vintage: 197 economies + 13 aggregates,
  145 indicators, 1980-2031 including projections), `grunfeld` (panel),
  `airline` (ARIMA), `nile` (state space), `longley` (ill-conditioned
  regression), `nmes1988` (health economics: poisson/logit) and `pwt`
  (Penn World Table sample, CC BY 4.0).  `sysuse dir`
  lists them; `sysuse grunfeld, clear` loads one.  No files installed, works
  identically in the browser build.  Provenance and citations in
  data/SOURCES.md; regenerate the embedded source with tools/gen_sysdata.py.

## Not implemented

`append`, `while`, `program define` / ado-files, `mata`, `graph export`
(use `saving()`), survey estimation (`svy:`), `mixed`, general `gmm`,
`tobit`, `qreg`, `ologit`/`mlogit`, survival analysis (`stset`).
`merge m:m` is excluded on purpose.

Accepted by the parser but refused by the command, with a message, until
they are implemented: `if`/`in` on the time-series estimators (`arima`,
`newey`, `dfuller`, `pperron`, `var`, `ucm`, `sspace`, `dfactor`); weights
on every estimator except `regress`; `by:` on anything other than
`generate`, `replace`, `egen`, `summarize`, `drop` and `keep`.  No command
ignores a qualifier: `make qual-test` checks that.

`COMPATIBILITY.md` holds the full contract and the differences list.

## Checking tea against Stata

`tools/compare/` has a do-file that runs unchanged in tea and in Stata and
a script that compares the two logs, result by result.  It needs your own
copy of Stata.  The do-file prints 2271 results; the 2230 confirmed in
StataNow 19.5 so far are kept in `tools/compare/stata19.pins`, and
`make compare-test` checks tea against them on every build.  They cover
data management, linear and panel models (balanced and not), factor
variables and `margins`, limited dependent variables, `tabulate`,
`merge`, `reshape`, time-series tests, `arima` and `var`.  See
`tools/compare/README.md`.

## History

Release-by-release notes: the "Done" list in `ROADMAP.md` for the early
versions, the per-version sections of `COMPATIBILITY.md` from v1.6.6 on,
and `git log`.  Open defects and their fixes: `KNOWN_BUGS.md`.

## Build hygiene

The Makefile uses `-MMD -MP` so editing any header rebuilds every
translation unit that includes it. (An earlier session hit a stale-object
ABI mismatch from a header change that only `make clean` would have fixed;
that class of bug is now structurally prevented.)
