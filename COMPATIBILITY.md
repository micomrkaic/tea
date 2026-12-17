# Compatibility contract

**tea is a proper subset of Stata.**

Every tea do-file must run unchanged in Stata.  This is the project's
primary design rule and it takes precedence over every other
consideration including elegance, ergonomics, and consistency.

## What this means concretely

- Every tea command, option, and function — if it exists in Stata, must
  behave identically.  If it does not exist in Stata, it must not exist
  in tea, or it must be opt-in via the `--tea-extensions` flag.
- Default runtime mode is `--strict-stata`.  Anything Stata wouldn't
  accept is rejected.
- The `.dta` format is the supported exchange format.  Tea reads and
  writes Stata 14+ (.dta format 118).
- Numerical output should match Stata to at least 6 digits on
  coefficients and 4 digits on standard errors.

## What this rules out

- "Tea has a better way to do this" — if it conflicts with Stata, it's
  out, even if Stata's behavior is awkward.
- Convenience extensions that aren't gated behind `--tea-extensions`.
- Silently accepting commands or options Stata wouldn't accept.
- Output formats that don't match Stata's (table headers, column
  widths, statistical reporting conventions).

## What this rules in

- Implementations more efficient than Stata (different algorithm, same
  result) are fine.
- Bug-for-bug compatibility is NOT required — if Stata has a known bug,
  tea may produce the correct result.  This is the one explicit exception.
- Performance, error messages, REPL ergonomics may differ as long as
  the observable behavior on do-files matches.

## Storage-type semantics

Stata has five numeric storage types (`byte`, `int`, `long`, `float`,
`double`) and per-variable width.  Tea stores all numeric values
internally as IEEE double regardless of declared type.  This is a
**deliberate design decision** locked in v0.1; it simplifies the
engine and is invisible to users in almost all cases.

### How the round-trip works

- **Reading `.dta`**: every numeric storage type (byte/int/long/float/
  double) is upcast to double on load.  No value changes — the bit
  patterns of float and the integer ranges of byte/int/long all fit
  losslessly in double.  This costs RAM relative to Stata's native
  representation, but no precision.

- **Writing `.dta`**: every numeric column is per-column compressed to
  the smallest Stata type that fits its actual values losslessly,
  matching what Stata's own `compress` command would produce.  Files
  saved by tea open in Stata with the same storage types they'd have
  if a Stata user had run `compress` before `save`.

- **In-memory**: the type qualifier on `gen byte x = ...` is accepted
  but is essentially a hint that affects nothing at runtime.  The
  column is double; on save, if every value of `x` fits in a byte, it
  will be written as a byte.

### Where this diverges from Stata

In strict Stata, declaring `gen byte x = 1` and then attempting
`replace x = 999` is an error (999 exceeds byte range).  In tea, the
declared type is advisory, so the replace succeeds; on save, the
column is written as the smallest type that fits 999 (int).  This is
one observable behavioral divergence from Stata, in the direction of
permissiveness.

Storage-type strictness will be available as a `--tea-extensions`
opt-in in a future release if there's demand.  In the meantime,
strict storage-type enforcement is documented as a known divergence,
not a bug.

## Documented no-op options

These Stata options are accepted by tea but have no effect, because the
underlying behavior they control isn't relevant in tea's environment:

- `set more on/off` — pagination.  Tea doesn't paginate output; rely on
  your terminal's scrollback or `log using FILE` to capture output for
  later review.  Modern terminals make pagination obsolete.
- `set linesize N` — line wrapping width.  Tea doesn't wrap; if you
  want narrower output, resize your terminal.
- `set matsize N` — maximum matrix size.  Tea has no fixed matrix-size
  limit.
- `set type float|double` — default storage type for new numeric
  variables.  Tea stores all numerics as double regardless.
- `compress` — Stata's `compress` reduces in-memory storage by picking
  the smallest type per column.  Tea is always uncompressed (double)
  in memory; on `save`, columns are automatically compressed.  So
  `compress` issued by the user is a no-op.
- `recast TYPE varlist` — change the storage type of existing
  variables.  Tea's storage is type-agnostic; the declared type is
  updated but the in-memory representation does not change.

Each of these can be set in a do-file without consequence; the
operation is silently a no-op.

## Current tea-extensions

The following are accepted only with `--tea-extensions`.  All produce
a clear "tea extension" error message in strict-stata mode (the
default).

- **`mkdir DIR, recursive`** (and the `p` alias) — creates intermediate
  parents like `mkdir -p`.  Stata's `mkdir` creates only one level.

This list is intentionally short — most things you might expect to be
tea-extensions are actually documented Stata commands (`dir`/`ls`/`rm`
are all official Stata, despite their Unix flavor).

## Stricter than Stata, on purpose

Compatibility is the rule.  A departure from Stata is decided case by
case and the number of them is kept small (`ROADMAP.md`, rule 3).  This
is the whole list; a difference from Stata that is not here is a bug.

- **`c()` values tea does not have are an error** (code 198), both as
  `c(name)` in an expression and as `` `c(name)' `` in a macro.  tea has
  `c(N)`, `c(k)`, `c(pi)`, `c(current_date)`, `c(current_time)`,
  `c(pwd)`, `c(os)`, `c(dirsep)` and its own `c(tea_version)`.  Stata
  expands an undefined `` `c(name)' `` to nothing and continues, and so
  did tea up to v1.6.73: a do-file that read `` `c(username)' `` ran on
  with an empty string in its place.  (Error: v1.6.74; date, time,
  folder, system and separator: v1.6.75.)
- **`display` with a format of the wrong kind is an error** (code 120):
  a numeric format on a string, `display %9.2f "abc"`, or a string
  format on a number, `display %9s 5`.  Stata sets the format aside and
  prints the value (run 11 of the comparison, block k4), which hides
  the mistake.  (Error: v1.6.77 to v1.6.79 and from v1.6.81; v1.6.80
  did as Stata does.)
- **`merge m:m` is refused.**
- **`xtabond` without `noconstant` is refused** (code 198).  tea's
  model has no constant; Stata's default reports one, with the other
  coefficients unchanged (run 15 of the comparison).  Rather than print
  a table that lacks a row Stata's has, tea asks for the option that
  makes the two tables the same.  (v1.6.88.)
- **A matrix subscript out of range is an error** (code 503): `b[1,4]`
  where `b` is 1 by 3.  Stata gives a missing value and no error (run
  20 of the comparison, pin `t1.range.rc`), and the missing value then
  travels through whatever is computed from it.  (v1.6.92; ruled
  2026-12-12.)

## More than Stata

Where tea leaves a result that Stata does not, no Stata do-file is
broken by it, and it is not a difference to be removed.  The list:

- **`histogram` leaves seven results in `r()`**: `r(N)`, `r(bin)`,
  `r(width)`, `r(start)`, `r(min)`, `r(max)`, `r(area)`.  Stata's
  `histogram` leaves nothing there (run 28 of the comparison, 26 pins);
  its bins are had from `twoway__histogram_gen`, which tea has as well
  and through which the two programs are compared (block w2).  (Kept
  by ruling, 2026-12-15.)
- **`name(NAME)` writes `NAME.svg`** besides keeping the graph in
  memory, and `graph save FILE` writes `FILE.svg`: on a command line
  the file is what there is to look at.
- **`arima` leaves `e(se_sigma)`**, the standard error of sigma, which
  in Stata is read from `e(V)`.  (Kept by ruling, 2026-12-16.)
- **`xtivreg, fe robust`**: the word `robust` is taken as
  `vce(robust)`.  Stata takes only `vce(robust)` there and returns
  error 198 for the word (run 42).  With `re` tea refuses the word as
  Stata does.  (Kept by ruling, 2026-12-17.)
- **`sspace` fits a model in which constraints fix every parameter**:
  the filter runs and the log likelihood, `predict` and `estat ic` are
  there.  Stata returns error 3200 (run 34, pin `y6.fixed.rc`).  (Kept
  by ruling, 2026-12-16.)
- **`predict` after `sspace` gives `xb` and `residuals` with
  `smethod(filter)`**: from the states given the data up to each
  period.  Stata returns error 184 (run 36); it has `filter` for the
  states only.  (Kept by ruling, 2026-12-16.)

## Reporting compatibility breaks

If you find a tea behavior that differs from Stata, file a bug.
Include:

- The shortest do-file that reproduces the divergence.
- The Stata output for the same input.
- The tea output.

These are treated as bugs, not feature requests.

## Graphics option tolerance (v1.6.6)

Inside graphics commands (`twoway`, `graph box`, `graph combine`, and
their options), unknown **cosmetic** suboptions are accepted and
ignored rather than rejected: Stata's graph grammar has a very long
tail of decorations (`intensity()`, `medtype()`, `box()`, marker
sizing, scheme controls, ...) and real-world do-files nearly always
carry some.  Structure is still strict — an unknown plot type, a
missing variable, a malformed series, an unbalanced paren, or a
name() collision all fail loudly with the usual return codes.
Everywhere outside graphics, tea remains strict about unknown options.

Documented graphics deviations from Stata:

- `name(NAME)` also writes `NAME.svg` to the working directory (Stata
  keeps named graphs only in memory until `graph export`).
- `twoway` sorts each `line` / `lowess` series by x before connecting
  (Stata connects in data order); scatter order is irrelevant.
- The legend is a simple swatch list drawn inside the plot region,
  top-right, rather than Stata's below-plot legend.

## Time-series inference tier (v1.6.35)

- Unit-root p-values (printed as "Approximate p-value for Z(t)") were computed by
  probit-space interpolation through the finite-sample 1/5/10%
  MacKinnon (2010) response-surface quantiles until v1.6.65.  Since
  v1.6.66 they are the MacKinnon (1994) p-value regressions; see the
  v1.6.66 section.  The rest of this paragraph describes the old form.  Test statistics and the
  printed critical values match Stata/statsmodels exactly; mid-range
  p-values can differ by ~0.02 (e.g. 0.3548 vs 0.3725).
- var: Sigma uses the ML divisor T, as Stata does.  statsmodels
  divides by T-k, so its orthogonalized IRFs differ by the factor
  sqrt(T/(T-k)); the Phi matrices agree exactly.
- vecrank prints Osterwald-Lenum (1992) 5% trace critical values —
  Stata's tables.  statsmodels prints MacKinnon-Haug-Michelis values
  (e.g. 29.68 vs 29.80 at m-r=3).  Trace statistics agree exactly.
- irf is an in-memory subset (create/table from the last var); no .irf
  files, sets, or fevd.  lpirf is univariate (own-shock responses).

## State-space tier, release one (v1.6.36)

- ucm uses EXACT diffuse initialization (Koopman 1997) with univariate
  filtering; log-likelihoods match statsmodels' use_exact_diffuse=True
  to 5 decimals.  Stata's ucm approximates the diffuse prior with a
  large kappa, so reported log-likelihoods can differ in the diffuse
  terms; variance estimates and smoothed states should agree to
  reported precision.
- The ML optimizer (BFGS, central-difference gradients, three
  deterministic starting points) can in principle land at different
  points of a flat likelihood across BLAS backends; regression goldens
  therefore round derived series before summarizing, and the release
  gate enforces cross-rig identity of everything printed.
- Release one implements models ntrend/llevel/lltrend/rwalk/rwdrift +
  dummy seasonal; cycles, sspace, dfactor, and exact-ML arima follow
  per DESIGN_SSPACE.md.

## Exact-ML arima (v1.6.37)

- arima now computes exact maximum likelihood through the state-space
  engine (differencing first, mean/regression-intercept
  parameterization for the constant — both Stata's conventions).
  Verified against statsmodels exact ML: identical log-likelihoods to
  4 decimals on AR, MA, ARMA-with-constant, ARIMA(0,1,1), and
  regression-with-ARMA-errors test problems.
- Standard errors were OIM until v1.6.66: the numerical Hessian of the
  exact likelihood (computed in the transformed parameter space, delta
  method back).  Since v1.6.67 the default is OPG, as in Stata, and
  `vce(oim)` gives the Hessian form; see the v1.6.67 section.  Note also that statsmodels' cov_type='oim' for
  ARMA terms is itself an approximation: the finite-difference Hessian
  of statsmodels' own log-likelihood at its own optimum reproduces
  tea's standard errors (to 5 decimals), not the ones statsmodels
  reports.

## dfactor and the constraints subsystem (v1.6.39)

- dfactor is exact ML via the state-space engine, k <= 4 factors with
  full interacting AR(p <= 4) dynamics, Var(v)=I normalization, iid
  idiosyncratic errors (idiosyncratic ar() is staged).  Verified
  against statsmodels DynamicFactor: k=1 demeaned loglik identical to
  5 decimals; a k=2 model identified by a triangular constraint
  reproduces the unconstrained statsmodels optimum's loglik exactly
  (constraints used for identification are normalizations and cost
  zero likelihood).  On boundary (Heywood) cases tea's multistart
  optimizer reaches higher likelihoods than statsmodels' default.
- k >= 2 without constraints() runs, per Stata, but is identified only
  up to rotation; tea prints a note.  Goldens and the Stata check
  script only ever lock constrained forms.  A deterministic sign
  convention (first loading positive) is applied when unconstrained.
- constraint define/list/drop implements Stata's linear-constraint
  language; constraints are parsed at estimation time against the
  model's parameter names.  Estimation under R theta = r is by exact
  reparameterization theta = theta_p + N psi (SVD null basis), so any
  linear constraint set is handled without penalties or Lagrangians.
  Constrained coefficients print with "(constrained)".  Constraints on
  variance parameters are not accepted in this release.
- The nonstationarity guard: a factor transition with roots on or
  outside the unit circle is rejected during likelihood evaluation by
  positive-definiteness of the Lyapunov solution (an algebraic
  solution exists for many explosive T; only the PD one is a
  covariance).

## sspace subset (v1.6.40)

- sspace implements time-invariant stationary models: state equations
  linear in lag-1 states (higher lags via auxiliary identity states),
  observation equations linear in contemporaneous states with
  optional constants and per-equation noerror; covstate(identity)
  default and covstate(diagonal), covobs(diagonal) only (the engine's
  diagonal-H requirement).  Identification is the user's job through
  the constraints subsystem, as in Stata.  Nonstationary
  specifications are evaluation errors (the PD-Lyapunov guard);
  Stata's diffuse option is staged.
- Verified: the AR(1) written as sspace reproduces arima's exact ML
  to reported precision INCLUDING the OIM standard error (same
  likelihood through a different front door); a noisy-AR(1)
  signal-extraction model matches a hand-written statsmodels custom
  MLEModel's optimum to 5 decimals; identity-vs-diagonal
  normalizations reach identical likelihoods with the scale migrated
  into the loading.

## set seed and the Box-Muller spare (Bug 40, v1.6.40)

- tea_srand previously reset the PCG stream but not the Box-Muller
  spare, so after an odd number of prior normal draws a stale spare
  survived `set seed` and shifted the post-seed stream by one draw.
  Stata's set seed fully determines subsequent draws; tea's now does
  too.  No shipped golden depended on the buggy behavior (all
  mid-file re-seeds in the suite happened to sit at even draw
  parity), so no golden changed.

## State-space extensions (v1.6.41)

- sspace gains the diffuse option (Pinf = I, no stationarity
  requirement): the local level written as sspace reproduces ucm
  llevel exactly.  dfactor gains observation-equation ar(1)
  (idiosyncratic AR errors move into the state; verified against
  statsmodels error_order=1 to 5 decimals).  arima gains
  sarima(P D Q s) multiplicative seasonal terms (airline
  (0,1,1)(0,1,1)12 matches statsmodels/Stata's canonical fit; note
  tea, like Stata, includes a constant unless noconstant, while
  statsmodels SARIMAX defaults to no trend).  ucm gains cycle (one
  first-order damped stochastic cycle; damping and frequency
  reported with delta-method SEs).
- Discrepancy found and documented in tea's favor: on a mixed
  initialization (diffuse level + stationary cycle),
  statsmodels' use_exact_diffuse log-likelihood differs from the
  large-kappa limit of the diffuse likelihood by ~2.09 on our test
  problem, while tea's exact-diffuse value equals the kappa-limit to
  5 decimals at kappa = 1e6, 1e8, and 1e10.  The kappa-limit is the
  definition; tea matches it.

## Panel depth tier (v1.6.42)

- areg: within transform on absorb() groups; coefficients and
  classical SEs identical to regress with the dummy set (verified to
  every printed digit); df = N - K - G; robust/cluster sandwiches use
  the dummy-equivalent df.  xtivreg: fe only (within transform +
  2SLS, df = N - K - N_g; re staged); robust clusters on the panel,
  Stata's convention.  xtabond: lags(1), GMM-style non-collapsed
  level instruments for the lagged dependent variable (maxldep() to
  cap), strictly exogenous regressors self-instrumented in
  differences, one-step H-weight (tridiagonal 2,-1), twostep option;
  Windmeijer correction STAGED — two-step conventional SEs print a
  downward-bias note; AR(1)/AR(2) tests staged; Sargan reported.
- xtabond verified against an independent numpy referee implementing
  the same Arellano-Bond formulas: coefficients, conventional and
  robust SEs, and the Sargan statistic identical to every reported
  digit on a 200x8 panel with 22 instruments.

## noconstant ANOVA and option hygiene (v1.6.48)

- regress with noconstant now follows Stata's convention: the ANOVA
  decomposes about zero (uncentered total SS, df_total = N, R-squared
  = 1 - RSS/sum(y^2)).  Previously the centered TSS produced negative
  Model SS and R-squared for through-origin fits.  Verified against
  statsmodels to printed precision.
- Unknown or misspelled options are now Stata's r(198) instead of
  silent no-ops, enforced by consumption tracking in the dispatcher;
  commands that parse their own option syntax (graph family, outreg2,
  file) are exempt by declaration.  save now genuinely enforces
  ,replace (it was documented but never read — tea silently
  overwrote).  ivregress rejects noconstant explicitly (it was never
  supported; previously ignored).

## Reserved variable names (v1.6.49)

- Stata's reserved words are now rejected as new variable names at
  all creation surfaces, r(198).  `gen ln = ln(x)` remains legal
  exactly as in Stata: functions are disambiguated by the paren, and
  the resolution order (function when followed by a paren, variable
  otherwise) matches Stata even after shadowing.

## Reference oracle and the decaf tier (v1.6.50)

- Stata pins are taken under `version 19` semantics (declared at the
  top of every tools/stata_check_*.do); each pin run self-documents
  its oracle (c(stata_version), edition, born date) in its log.
  tools/make_pin_data.do exports, from tea, all eight datasets the
  check scripts consume, with the same seeds and recursions as the
  regression tests.
- decaf tea (see DECAF.md) is the data-management build tier: the
  full data pipeline with the estimation tier compiled out and no
  LAPACK/BLAS in the link.  Data-management behavior is asserted
  byte-identical between the two tiers by the release gate.

## Qt desktop shell and the embed API (v1.6.51)

- src/tea_embed.h is the neutral embedding surface (init/exec/
  do-file/complete/interrupt + read-only frame accessors); the Qt
  shell (gui/, binary tea-qt, see GUI.md) is its first consumer.
- The interpreter gained a cooperative interrupt polled at every
  command boundary (run_line entry): --Break-- with rc=1, mirrored
  into _rc.  Covered by the embed-test gate.
- Web artifacts in web/ and docs/ remain as built at v1.6.50 (no
  wasm toolchain in this release environment; sources are unchanged
  in wasm-relevant paths except the additive tea_embed.c/interrupt
  hook).  Next emsdk-equipped release rebuilds and restamps them.

## GUI v2 layout and release tooling (v1.6.52)

- tea-qt console reworked to terminal-style interleaving (design
  decision: no separate command box); do-file editor dock added; the
  stale-plot bug fixed by baselining tea_graph.svg mtime at launch —
  the GUI smoke now proves it by planting a stale SVG in its cwd.
- Makefile: Qt6-first moc detection (a bare `moc` on PATH is usually
  Qt5's) and a qt-check preflight with install hints.
- tools/update.sh rewritten: re-execs from /tmp (self-overwrite
  hazard), fast-forwards a merely-behind master, refuses a diverged
  one with whole-tree-import recovery advice, and pushes master
  before the tag so a rejected push cannot strand a published tag.

## Console output-ordering protocol (v1.6.53)

- Fixed the tea-qt "doom loop": lineDone and pump chunks are queued
  from different threads, so the prompt could appear before a large
  command's final output chunks, which then landed after the prompt
  and were submitted as commands on the next Enter.  Two layers, both
  in gui/ only: output arriving while a prompt is active now inserts
  ABOVE the prompt (terminal semantics; the editable tail cannot be
  polluted), and the worker writes a one-byte `\x01` sentinel down both
  captured fds after each command — the window prompts only after
  lineDone AND both sentinels, so output always precedes its prompt.
- The GUI smoke now runs `help` (the original trigger) and asserts
  the console contains no "unrecognized command" pollution and the
  document ends at a fresh prompt.

## Browser fixes and the toolchain transplant (v1.6.54)

- Splash bug fixed: the terminal banner carried HTML-comment stamping
  markers inside a JS string, which xterm printed literally.  The
  banner now uses TEA_NAME/TEA_TAG consts stamped by the same make
  rules that stamp the page markers.
- `set more on` now says so when paging cannot function (browser
  builds, and any non-terminal stdout such as tea-qt or pipes)
  instead of silently doing nothing.
- The wasm engines (full + decaf) are rebuilt at current sources with
  a from-scratch toolchain (apt emscripten 3.1.6, freshly compiled
  CLAPACK/GSL/ReadStat/zlib per WASM_NOTES.md).  All 80 goldens
  reproduced byte-identically across the toolchain change — the
  strongest evidence yet for the output promise.

## The pager actually pages (v1.6.55)

- `set more on` previously paged exactly two commands (list, describe)
  — the hand-wired sites.  Paging is now centralized in the output tee,
  so every command in the main TU pages: help, tabulate, summarize,
  codebook, and the rest.  q aborts the current command's remaining
  screen output (the log stays complete); each input line gets a fresh
  screen budget (native statements included).
- Two bugs found by the new pty gate (tests/embed/more_pty_test.py,
  `make more-test`, in `make gate`): the reset originally lived in
  run_command and missed native statements, and the pager's own
  --Break-- line was counted by the tee at a full-screen counter,
  re-pausing recursively and eating the next command's first
  keystroke.  Pipes cannot test a pager — its isatty guard is the
  point — hence the pty driver.

## Title stamping (v1.6.56)

- The browser tab still showed stamping markers: <title> is RCDATA,
  where HTML comments are literal text, unlike the body divs where
  the marker scheme is valid.  The title is now stamped by matching
  the tag itself; markers removed from it.
- Also fixed in v1.6.56: the wasm harness's intermittent 79/80 —
  node's process.exit() discards queued async stdout, so print-heavy
  tests under container load lost their output tail with a clean exit
  status, masquerading as golden mismatches (39_tier4, 73_dfactor at
  varying lines).  The per-test runner now drains stdout before
  exiting, and the harness reports child death (signal/status)
  distinctly from a real golden diff.

## Install targets, man page, loader hardening (v1.6.57)

- `make install` / `make uninstall`: user-local by default (~/.local),
  PREFIX-overridable; installs tea + tea-decaf + tea-qt (when built),
  man/tea.1, and the doc set.  tea is a self-contained binary — the
  bundled datasets and help text are compiled in — so the installed
  binary runs correctly from any directory with no runtime assets.
- man/tea.1 (generated from man/tea.1.in with the release version).
- Browser loader hardened against truncated downloads: the fetched
  module is structurally validated (WebAssembly.validate + length
  check) before instantiation; an incomplete module triggers ONE
  refetch with cache:'reload', which bypasses and replaces a poisoned
  HTTP-cache entry (corporate proxies truncate multi-MB transfers and
  browsers replay the cached partial body on every reload).  A second
  failure reports byte counts and the hard-refresh remedy instead of
  raw CompileError internals.
- gui/tea_qt.moc had escaped into git: it is moc-generated and
  Qt-version-specific, so a committed copy breaks `make gui` on any
  machine with a different Qt.  Now ignored; update.sh untracks it
  idempotently.

## Loader: compressed transfers (v1.6.58)

- v1.6.57's loader rejected PERFECT modules on GitHub Pages: the new
  length check compared received bytes against Content-Length, but
  Pages serves tea.wasm with Content-Encoding: gzip, so Content-Length
  is the COMPRESSED size (~36%) while fetch delivers the decompressed
  stream — every load "failed" with more bytes received than declared.
  The length check is gone; WebAssembly.validate is the completeness
  test (it is what catches real truncation).  The page smoke gained a
  `compressed` scenario serving a full body under a gzip-sized
  Content-Length, which reproduced the field failure before the fix.
  Lesson recorded: the smoke's fetch stub had tested the assumption
  (honest lengths), not the web.

## Native TAB completion segfault (v1.6.59)

- Any command-position TAB in the native REPL segfaulted: interp.c's
  readline completer redeclared the dispatch table with its own stale
  4-field shadow struct, so once Disp grew its 5th field (rawopts,
  v1.6.4x) the completer walked TABLE with the wrong stride and
  dereferenced an int as a pointer.  The shadow struct is gone;
  command names now come from a tea_cmd_name(i) accessor exported by
  commands.c, which cannot drift from the real layout.
- The gap that let it ship: the GUI/browser complete through
  tea_complete() (same TU, real struct) and no gate ever pressed TAB
  in a terminal.  New pty gate (tests/embed/complete_pty_test.py, in
  make gate) presses TAB in command position, after `help`, and on
  variable names; it crashes the v1.6.58 binary and passes the fix.

## WEO vintage refresh (v1.6.60)

- Bundled `sysuse weo` refreshed from the April 2026 to the October
  2026 WEO database (data portal export, tools/curate_weo.py, same
  schema: 197 economies + 13 aggregates x 1980-2031, 145 indicators;
  10174 obs, was 10168).  History is unchanged; 2024 actuals and
  projections are revised, so goldens 41/65/71 were re-blessed (71's
  VAR runs into the revised years; 70's unit-root sample is historical
  and did not move).
- The TS pin scripts draw weo_usa from the bundled weo via
  tools/make_pin_data.do, so Stata pins taken from now on are against
  the October 2026 vintage; no pins had been recorded against April.

## Wording and notices (v1.6.61)

- The start-up banner (terminal and browser) now reads "Free easy data
  analysis"; the old line described tea by reference to Stata.  No
  command, option or output other than that banner line changed.
- Documentation pass merged just before this release: tea is described
  as inspired by Stata; statements of exact equivalence became
  statements of design intent; README, quickstart, manual and man page
  carry one notice (no StataCorp affiliation, trademark, no StataCorp
  code or documentation, no certified compatibility, no warranty).
- New THIRD_PARTY_NOTICES.md and licenses/ for the libraries shipped in
  the browser bundle, and an IMF source line for the bundled WEO data in
  data/SOURCES.md; both are installed by `make install` and served
  beside the browser bundle.

## Output notes in tea's own words (v1.6.62)

The explanatory text that estimation and test commands print around
their tables is rewritten.  Table structure, column heads, statistic
labels and every number are unchanged; only sentences and annotations
moved.  Anything that parses tea's output by matching these lines needs
updating.

- `xtreg`: the note beside `rho` now says what it measures (the share
  of variance from the panel effects), and the closing line reads "Test
  that the panel effects are jointly zero: F(.., ..) = .., p = ..".
- `hausman`: new title line; columns are headed `fe`, `re`, `fe - re`
  and the standard error of the difference; the footer says in plain
  words when each estimator is consistent, states the null hypothesis,
  and gives the statistic as d'[V_fe - V_re]^(-1)d with its p-value.
- `ttest` (all four forms): the footer gives the definition of the
  tested quantity, the null hypothesis with t and its degrees of
  freedom, and one line of p-values, one per alternative.
- `margins`: the header names the standard-error method and covariance
  in words, the quantity the effect is on, and whether the derivative is
  averaged over the sample or evaluated at the sample means.
- `ivregress`: the footer lists "Endogenous regressors" and
  "Instruments used".
- Cluster note, everywhere: "(standard errors clustered on VAR: G
  clusters)".
- `dfuller`, `pperron`: the p-value line now says how it is obtained
  (interpolated between the MacKinnon critical values), which is what
  the code has always done; the drift variant says which t distribution
  Z(t) is referred to.
- `areg`, `xtivreg`, `xtabond`: the standard-error and instrument notes
  and the Sargan line are reworded.

Eleven goldens were re-blessed (29-33, 35, 37, 39, 41, 69, 70).  The
diff was checked line by line: no digit of any estimate, standard error,
statistic or p-value changed.

## Tea's own labels throughout (v1.6.63)

Second pass over printed output.  v1.6.62 rewrote the explanatory notes;
this release gives titles, column heads, statistic labels and the
data-management messages tea's own wording.  Table structure, column
positions and every number are unchanged.  Output-parsing scripts need
updating.

- Coefficient tables, every estimator: columns are headed `Estimate`,
  `Std. error` (or `Robust SE` / `Cluster SE`), `t` or `z`, `p-value`,
  `lower 95%`, `upper 95%`, and now line up exactly over the numbers.
- Header blocks: `Observations`, `p-value (F)`, `p-value (chi2)`,
  `Adjusted R-sq`, `McFadden R2`, `Log-likelihood`, `Panel variable`,
  `Number of panels`, `Obs per panel`.
- Titles: panel regressions are "Panel regression, fixed effects
  (within)", "... random effects (GLS)", "... between (on panel means)";
  also "IV regression, two-stage least squares", "ARIMA model",
  "... unit-root test", "Johansen cointegration rank test", "OLS with
  Newey-West (HAC) standard errors".
- `regress, robust` now prints the same compact header as the cluster
  variant instead of an ANOVA header with no rows.
- `logit` / `probit` / `poisson`: the two likelihood lines read
  "Log-likelihood at the start" and "Log-likelihood after N steps".
- `test` and `lincom`: hypotheses are numbered `[1]`, `[2]`; `test`
  prints the statistic and its p-value on one line.
- `summarize` and `ttest`: the count column is `N`; `summarize, detail`
  uses `Quantiles`, `Lowest`, `Highest`, `Sum weights`.
- `describe`: "Dataset in memory", `observations:`, `variables:`.
- `tabulate`: `Count`.  `tabstat`: "Statistics:", "variables:",
  "grouped by:".  `codebook`: `kind`, `distinct values`, `min, max`.
- `tsset` / `xtset`: `panel id:`, `time:`, `step:`; `xtdescribe` follows.
- `merge`: the result table reads "Merge result", "Unmatched", "master
  only", "using only", "In both".
- Messages: "(N values changed)" after `generate` and `replace`,
  "(saved FILE)", "(N observations)" for `correlate`, "(N duplicate
  observations removed)".
- Unchanged on purpose: error messages, and terms that are plain
  statistics rather than anyone's house style (R-squared, Root MSE,
  the ANOVA table, Mean, Std. dev., Min, Max, sigma_u, rho).

Fixed on the way: an unknown command in a do-file printed its "line N:"
prefix twice.

74 goldens were re-blessed.  The set of numbers in each file was
compared before and after: the only differences are digits that belong
to labels (the two `95`s in the new interval heads, the `0` of the old
"Iteration 0" line, the `2` of two retired labels).

## Desktop app: theme, font, layout, line editing (v1.6.64)

This release changes `tea-qt` only.  The interpreter, its output and
every golden are untouched.

- View > Theme: System, Light or Dark, switched at once and
  remembered.
- View > Console font…, Larger text, Smaller text, Default font.  The
  default is now the desktop's own fixed-pitch font instead of a
  family requested by name.
- The window layout (size, position, where each dock sits) is
  remembered between sessions; View > Reset layout restores the
  shipped arrangement.
- The prompt takes the readline editing keys: Ctrl+A, Ctrl+E, Ctrl+B,
  Ctrl+F, Ctrl+K, Ctrl+U, Ctrl+W, Ctrl+Y, Ctrl+P, Ctrl+N, and Ctrl+R
  for a backward search of the history.  `GUI.md` has the table.
- Two things moved to make room: Ctrl+A in the console no longer
  selects everything (use the right-click menu), and File > Quit now
  closes the window, so the layout is saved on the way out.
- `make gui-test` drives each of those keys and the theme switch.

## Nothing ignored in silence (v1.6.65)

This release is about one kind of bug: tea accepting something and then
carrying on as if it had not been written.  It began as four reported
defects and an audit that ran every command with and without each
qualifier.  Scripts that were silently wrong now either give the right
answer or stop with an error; a few lines that used to run will now stop.

### Qualifiers: `if`, `in`, weights, `by:`

- Every command either honors a qualifier or refuses it (r(101); r(190)
  for `by:`).  Before, more than twenty commands ignored `if` or `in`, most estimators
  ignored weights, and only `generate`, `replace` and `summarize` looked
  at `by:`.  `make qual-test` (tools/audit_qualifiers.py) now checks 294
  command and qualifier pairs and is part of `make gate`.
- Now honored: `if`/`in` on `collapse`, `recode`, `predict`, `xtivreg`
  and `export`; `in` on `tabulate`; `by:` on `egen`, `drop` and `keep`.
- Refused for now, where they used to be ignored: `if`/`in` on the
  time-series family (`arima`, `newey`, `dfuller`, `pperron`, `var`,
  `ucm`, `sspace`, `dfactor`, `tsfilter`, `xtabond`), on `pwcorr`,
  `codebook`, `encode`, `margins` and `use`; weights on `logit`,
  `probit`, `poisson`, `ivregress`, `areg`, `xtreg`, `correlate`,
  `tabstat`, `ttest` and the graph commands; `by:` on everything except
  `generate`, `replace`, `egen`, `summarize`, `drop` and `keep`.
- Under `by:`, a subscript counts within the group.  `by id: gen lag =
  x[_n-1]` used to read the first rows of the dataset for every group
  after the first.
- `by:` on data that are not sorted stops the do-file (r(5)).  It used to
  print "not sorted" and carry on.
- A bracket is a weight only if it stands alone and opens with a weight
  word.  `generate z = x[_n==1]` used to lose its subscript.
- `egen ..., by()` no longer leaves the data sorted by the by-variables.
- `preserve` / `restore` bring back the sort order and the
  `xtset`/`tsset` declaration.

### Stored results

- The results of a command replace those of the same kind from earlier
  commands.  After `regress y x1`, `_b[x2]` from an earlier model is
  missing; it used to be the old coefficient.  The same for `r()`.
- A result nobody stored is missing (`.`); it used to print as its own
  name.  `floor(mean)` is no longer read as `floo` + `r(mean)`.
- `summarize, detail` stores `r(p1)` ... `r(p99)`, `r(skewness)`,
  `r(kurtosis)`; `summarize` stores `r(Var)` and `r(sum_w)`, and stores
  its results for the last variable of a list.  `ttest`, `correlate`,
  `lincom`, `dfuller` and `pperron` store results; all estimators store
  `e(cmd)` and `e(depvar)`, which come through as strings.
- `estimates restore` brings back `_b[]`, `_se[]` and the `e()` scalars.

### Numbers that change

- Percentiles follow one rule everywhere (`summarize, detail`, `tabstat`,
  `egen`, `collapse`): with P = N*p/100, the value at position ceil(P),
  or the mean of positions P and P+1 when P is whole; with weights, the
  same on the running total of the weights.  Three commands used three
  interpolation rules before.
- Skewness and kurtosis in `summarize, detail` use the moments about the
  mean divided by N (m3/m2^1.5 and m4/m2^2).  The sample variance was
  used before, which made both too small by (1-1/N)^1.5 and (1-1/N)^2.
- `export delimited` writes each number so that it reads back exactly.
  It used to write the four-significant-digit display form: 1234.5678
  left as 1235.

### Commands

- `ivregress 2sls y (x = z) w`: `w` is a regressor.  It used to be
  dropped.  A row with a missing instrument is left out; it used to
  stop the command.
- `collapse`: `(median)`, `(p1)` ... `(p99)`, `(iqr)`, `(firstnm)`,
  `(lastnm)`; `newname = var`; weights as expressions.  `(median)` and
  any unknown word used to give the mean.  Everything is checked before
  the data are touched.
- `export excel` writes a real .xlsx workbook (it wrote CSV text under
  that name), with `firstrow(variables|varlabels)`, `sheet()`,
  `nolabel`.  Both exports take a varlist, `if`, `in` and `replace`, and
  refuse to overwrite a file without `replace`.
- `areg` accepts `vce(robust)` and `vce(cluster v)`.
- `recode`: `min`, `max` and `.a` are read as such (they became 0); an
  unreadable rule is an error; `if`/`in`; `copyrest`.
- `egen`: an unknown function is an error (it produced a column of
  missing values); `pctile()` is recognized; rows excluded by `if` get
  missing.
- `display` is rewritten: several values on one line, `%` formats,
  `_newline`, `_column()`, `_skip()`, `_dup()`, `_char()`, `_continue`.
  An element it cannot evaluate is an error; it used to be printed as
  typed.  `local x = exp` with a bad expression is an error too.
- Scalars work: `scalar s = exp`, then `s` or `scalar(s)` in any
  expression; `scalar list`, `scalar drop`.
- `capture noisily` shows the output and keeps the return code.
  `quietly` is quiet for every command (it was not for `ttest`).

### Comparing with Stata

`tools/compare/` holds a do-file that runs in both programs and a script
that compares the two logs: 390 results across data management, linear
models, limited dependent variables and time series.  See
`tools/compare/README.md`.  The linear-model results in it agree with an
independent numpy calculation to ten digits.

### Open

- `ivregress` standard errors use the N-K correction.  Whether that is
  the convention to keep is for the first Stata comparison to settle.
- The weighted forms of `collapse` and of the percentiles follow the
  definitions written in the source; they have not been checked against
  Stata yet.
- `display` still prints numbers with up to ten significant digits and a
  leading zero when no format is given.

## First comparison with Stata (v1.6.66)

`tools/compare/compare.do` was run in tea 1.6.65 and in StataNow 19.5 on
2026-12-09: 390 results.  341 agreed to seven digits, 49 did not.  This
release accounts for all 49.

### What agreed

Everything in data management: `by:` with subscripts, `egen`,
`summarize, detail` with and without weights (the percentile rule and
the skewness and kurtosis formulas adopted in v1.6.65), `collapse` with
every statistic and with fweights and aweights, `recode`, the numeric,
string and date functions, `correlate`, one-sample and paired `ttest`,
the delimited round trip.  `regress` in every form tried (classical,
robust, cluster, noconstant, aweight, fweight, `test`, `lincom`,
`predict`), `areg` in every form, `xtreg` fe and be coefficients and
classical standard errors, `logit` and `poisson` with classical standard
errors, `newey`, the Dickey-Fuller and Phillips-Perron statistics.

### What changed in tea

| Result | Was | Now |
|---|---|---|
| `missing(x, y)` | looked at `x` only | true if any argument is missing |
| `ttest x, by(g)` | group 1 = first value met in the data | group 1 = smaller value (sets the sign of t) |
| `ttest ..., welch` | alias of `unequal` | Welch's degrees of freedom |
| `ivregress` standard errors | RSS/(N-K), sandwiches scaled as in `regress` | RSS/N and no factor; the old form with the option `small` |
| `xtreg, fe` | no constant | `_cons` = ybar - xbar'b, with its standard error |
| `xtreg, fe` robust or cluster | (N-1)/(N-K) with K slopes | K counts the constant |
| `xtreg, re` | sigma_u from the variance of the fitted fixed effects | Swamy-Arora: between-regression residual variance, harmonic mean of T |
| `hausman fe re` | ignored the names, used the last fe and re fits | uses the stored models named |
| `probit` | expected information; stopped when the likelihood stopped changing | observed information; stops when the coefficients stop changing |
| `logit`, `probit`, `poisson` robust | N/(N-K) | N/(N-1); clustered: G/(G-1) |
| `dfuller`, `pperron` p-value | interpolated between critical values | MacKinnon (1994) response surface |

The `xtreg, re` and `probit` rows moved coefficients in the fourth or
fifth digit; the others moved standard errors, p-values or a sign.

### What was not a difference

- ARIMA(1,1,1) on the log airline series: 124.80 in tea, 127.03 in
  Stata.  That likelihood has two maxima.  tea's is the interior one
  (its value matches an independent exact-likelihood calculation to nine
  digits); the higher one sits at the edge where the MA root is one.
  The comparison file now uses models with a single maximum.
- Two results differed in the seventh digit because Stata's `generate`
  stores floats by default and tea stores doubles.  The comparison file
  now sets doubles on the Stata side.

### Also in this release

- `arima`: a Newton polish after BFGS (coefficients were right to four
  or five digits, now nine or ten); `e(sigma)`; coefficients reachable
  as `_b[ARMA:L.ar]`, `_b[ARMA:L.ma]`, `_b[ARMA12:L.ma]`,
  `_b[depvar:_cons]` as well as `_b[ar1]`, `_b[ma1]`, `_b[sma1]`.
- `tools/compare/stata19.pins` holds the 385 results confirmed so far.
  `make compare-test` (in `make gate` and in CI) runs the comparison in
  tea and checks every one of them.
- `compare.do` grew to 464 results.  The 79 new ones cover what this
  release changed without a Stata number to check against: the
  `ivregress` option `small`, clustered standard errors for the ML
  estimators, `xtreg, re` robust, the `e()` variance components, Welch's
  degrees of freedom, the five MacKinnon surfaces not exercised by the
  first run, and ARIMA coefficients.

### Open

- `arima` standard errors come from the observed information.  If
  Stata's default is the outer product of gradients, the standard-error
  pins of block d4 will differ on the next run while coefficients and
  likelihoods agree.
- The other state-space estimators (`ucm`, `sspace`, `dfactor`) use the
  same stopping rule `arima` had and probably need the same polish.
- `xtreg, fe` still reports sigma_u as before; the next run pins it.
- `xtreg, re` when both variance components are zero (an exact within
  fit and an exact between fit, as in the constructed data of test 31):
  theta is taken as 0 and the result is pooled OLS.  With the old
  sigma_u the same data gave theta = 1 and the fe estimates.  Neither is
  an estimate of anything; the case is noted because the golden moved.

## Second comparison with Stata (v1.6.67)

`compare.do` (464 results) was run in tea 1.6.66 and StataNow 19.5.
444 agreed, 20 did not.

### Confirmed by this run

Everything v1.6.66 changed without a Stata number to check against:
the clustered factor G/(G-1) for `logit`, `probit` and `poisson`; the
`ivregress` option `small` in its classical, robust and clustered forms;
Welch's degrees of freedom; `xtreg, re` with robust standard errors and
its sigma_u; the MacKinnon p-values with a constant and with a trend, on
both sides of each surface; the Phillips-Perron p-values; the ARIMA log
likelihoods.

### Changed in tea

| Result | Was | Now |
|---|---|---|
| `xtreg, fe`: sigma_u | sqrt(var(fitted effects) - sigma_e^2/T) | standard deviation of the fitted effects |
| `xtreg, fe`: rho | from that sigma_u | from the new one |
| `xtreg, fe`: R-squared between | that of the between regression | squared correlation of ybar_i with xbar_i'b |
| `xtreg, vce(cluster v)`, `v` not constant within panels | computed | refused, r(498), with a pointer to `areg` |
| `dfuller`, `pperron` with `noconstant`: p-value | from the no-constant surface | not reported; `r(p)` is missing |
| `arima` standard errors | observed information | outer product of gradients; `vce(oim)` for the old form |

On the fourth row: Stata's two standard errors for `xtreg, fe
vce(cluster year)` were identical to those of the fit before it, which
is what a refused command under `capture` leaves behind.  That is an
inference from the numbers, not from the log.  The comparison now pins
the return code so the next run says so directly.

### Not changed: the ARIMA estimates

tea and Stata report the same log likelihood to ten digits for each of
the three models.  Their coefficients differ by 1 to 20 parts in
100,000.  An independent exact-likelihood maximization of the
ARIMA(0,1,1) puts theta at 0.2721501; tea reports 0.2721501, Stata
0.2721401.  The gap is where Stata's optimizer stops, so tea was left
alone, and `stata19.pins` records Stata's values for block d4 with a
tolerance of 1e-3.  With outer-product standard errors tea's now agree
with Stata's to between one part in a million and one in ten thousand.

### State of the comparison

`stata19.pins` holds 461 of the 462 results `compare.do` prints; the
last is the return code just mentioned.  `make compare-test` checks all
461 on every build.

### Open

- The other state-space estimators (`ucm`, `sspace`, `dfactor`) still
  stop when the likelihood stops changing and still report
  observed-information standard errors.  They are not in `compare.do`.
- Unbalanced panels, factor variables, `margins`, `tabulate`, `merge`
  and `reshape` are not in `compare.do` either.

## Before the third comparison: panels with holes, factor variables, tabulate, merge, reshape, var (v1.6.68)

The five areas asked for next were added to `tools/compare/compare.do`
(blocks E to I, 477 new pins).  Writing them and running them in tea
alone, before any Stata run, turned up the following.  Every number
below was checked against an independent computation (numpy, pandas);
the conventions are Stata's as documented, and the next Stata run is
what confirms or corrects them.  `stata19.pins` still holds the 461
results Stata has confirmed; all 461 still agree.

### Results that were wrong

| What | Before | Now |
|---|---|---|
| `tabulate a b` | a one-way table of `a`; `b` was dropped without a word | a two-way table, with `chi2`, `lrchi2`, `V`, `row`, `column`, `cell`, `nofreq` |
| `tabulate x`, `x` numeric | values in string order (1, 10, 2), missing shown as a category | numeric order, missing left out unless `missing` |
| `regress y i.a#i.b` | only the cells where neither factor is at base | every cell but the one where both are (Stata's model; a different fit) |
| `regress y i.a#c.x` | a slope for the non-base levels only | a slope for every level, unless `x` is in the model too |
| `regress y i.a i.a#i.b` | `(K_a-1)(K_b-1)` cells | for each level of `a`, the non-base levels of `b` |
| `a#b` with bare names | `a` and `b` taken as continuous | factors, as in Stata |
| `i.x` with `if`, or with lags | levels and base from the whole dataset: levels outside the sample listed as omitted, and a base level outside the sample left the wrong level out | levels and base from the estimation sample |
| collinear regressors | the one with the smallest pivot was dropped, sometimes the constant | the later one in the list; the constant stays |
| `test` after `xtreg, re`, `logit`, `probit`, `poisson`, `ivregress`, `arima` | F with residual degrees of freedom | chi-squared; `lincom` reports z |
| `xtreg, re` table | t and its p-values | z |
| `corr(u_i, Xb)` in `xtreg, fe` | correlation over panels (-0.1698 on Grunfeld) | over observations (-0.1517) |
| `var ..., lags(1 3)` | fitted `lags(1)` | fits lags 1 and 3 |
| `var` standard errors | residual variance divided by T - K, labeled z | divided by T (`dfk` for T - K, `small` for t) |
| `merge 1:1` on a key that repeats | merged anyway | return code 459, data untouched |
| `merge` when `_merge` exists | overwrote it | return code 110 |
| `merge ..., assert()` that fails | printed a message, return code 0 | return code 9 |
| `merge ..., update` | `_merge` was 3 for every matched row | 4 where a missing value was filled, 5 where the two disagree |
| `merge ..., keepusing(typo)` | ignored | return code 111 |
| `margins` in a model with interactions or factor variables | treated every coefficient as a variable of its own: `dydx(x)` ignored `c.x#c.x` and `2.a#c.x`, and a factor level got a derivative | the derivative runs through every term; a factor level gets the change from its base |
| `margins` after `poisson` | used the probit formulas | the Poisson mean |

### Added

- Factor variables: `ib(first)`, `ib(last)`, `ib(freq)`, `ibn.`,
  `i#.var`; `_b[1.firm]` and `_b[1b.firm]` read 0 for a base level;
  `_b[c.x]` is `_b[x]`.
- `test` takes factor and time-series names (`test 2.firm 3.firm`,
  `test 2.firm = 3.firm`); `testparm` (`testparm i.firm`,
  `testparm i.era#c.value`).
- `tabulate`: `missing`, `sort`, `nolabel`, `generate()`; `tab1`;
  `r(N)`, `r(r)`, `r(c)`, `r(chi2)`, `r(p)`, `r(chi2_lr)`, `r(p_lr)`,
  `r(CramersV)`.
- `margins`: `post`; `dydx(factor)` for every level.
- `areg` reports `_cons` (the same number and standard error as
  `xtreg, fe`) and stores `e(N)`, `e(r2)`, `e(r2_a)`, `e(rmse)`,
  `e(rss)`, `e(tss)`, `e(df_m)`, `e(df_r)`, `e(df_a)`.
- `xtreg` stores `e(g_min)`, `e(g_avg)`, `e(g_max)`, `e(df_m)`,
  `e(rank)`; fe adds `e(F)`, `e(F_f)`, `e(corr)`, `e(df_r)`, `e(df_a)`,
  `e(rss)`; re adds `e(chi2)`, `e(Tbar)` and the spread of theta,
  `e(thta_min)` `e(thta_5)` `e(thta_50)` `e(thta_95)` `e(thta_max)`; be
  adds `e(rmse)`, `e(F)`, `e(df_m)`, `e(df_r)`.
- `regress` stores `e(rank)`, `e(mss)`, `e(rss)`, `e(ll)`, `e(ll_0)`.
- `var` stores its results (see the manual) and its coefficients as
  `_b[y1:L.y2]`.
- `describe` stores `r(N)` and `r(k)`; `c(N)`, `c(k)`, `c(pi)`.
- `reshape wide` orders the new variables by j value, then stub
  (`inc80 ue80 inc81 ue81`).

### Decisions that are yours

1. `tabulate` prints `Freq.`, `Percent`, `Cum.` where it printed
   `Count`, `Percent`.
2. `margins, dydx(*)` lists continuous variables first, then factor
   levels; Stata lists them in model order.
3. `e(theta)` is kept as the mean theta for unbalanced panels, next to
   the `thta_*` results.
4. After a failed `assert()` the merged data stay in memory.  That is my
   reading of Stata; the pin `h4.assert.rc` checks only the return code.
5. Refused, not implemented: `var` with `exog()` or `noconstant`,
   `tabulate` with `summarize()`, `exact`, `expected`, `matcell()`,
   `reshape` with no arguments (to undo the last reshape), `merge 1:1 _n`,
   `i(2 3).var`.

### Not checkable until the Stata run

The 477 new pins rest on my reading of Stata's conventions.  The ones I
am least sure of: `e(rmse_#)` in `var` (I divide by T - K), `r(N)` of
`tabulate` with aweights, the percentile rule behind `e(thta_50)`,
whether `_b[1.firm]` (without the `b`) reads 0 for a base level, and the
order of `reshape wide`'s new variables.

### Open

- Coefficient names are 32 characters; a longer interaction name
  (`3.industry_group#2.region_code#c.x`) is cut, and `predict` and
  `margins` then cannot rebuild that column.
- `i.var#c.L.x`: still no time-series operator inside a factor term.
- `areg` takes plain variables only (no `i.`, no `L.`).

## Third comparison with Stata (v1.6.69)

Run 3, StataNow 19.5 SE against tea 1.6.68: 939 results, 922 agreed to
seven digits.  Of the 17 that differed, 11 are the ARIMA estimates
already explained (block d4, recorded with a tolerance).  The other six
were three things, and tea was changed on all three.

| Pins | tea 1.6.68 | Stata | What it was |
|---|---|---|---|
| `f6.sum.b.value`, `f6.sum.b.capital` | 0.1156, 0.2307 | -0.1151, 0 | which collinear variable is omitted |
| `e1.fe.df_m` | 2 | 11 | `e(df_m)` after `xtreg, fe` counts the panel effects |
| `e7.re.thta_min`, `_50`, `_max` | 0.8612 | missing | no `e(thta_*)` for a balanced panel |

### Which collinear variable goes

v1.6.68 omitted the later of two collinear regressors.  That is not
Stata's rule: in `regress invest value capital vc`, with `vc = value +
capital`, Stata omits `capital`, not `vc`.  It omits `capital` in the
order `vc value capital` too, and of two indicators that add up to the
constant it omits the second.

One rule fits all four observations and is what tea now does: take the
constant first; then, each time, take the variable with the largest sum
of squares left once the variables already taken are projected out, the
earlier one on a tie; omit what is never taken.  (`vc` is the largest
and goes in first; `value` and `capital` then have exactly the same
amount left, and `value` is the earlier.)

Four observations do not pin a rule down.  Block f9 of `compare.do` puts
21 more arrangements to Stata, chosen so that the candidates disagree:
all the orders of the three variables, a variable and twice itself, a
variable and a thousandth of itself, exact copies, three indicators of
unequal size in four orders, `noconstant`, `xtreg` fe and re, `logit`.
For `capital value vc` this rule says `value` goes; "the variable with
the least variation goes" says `capital`.

### Found on the way

- `foreach x of local L` and `foreach x of numlist 1/3` ran their body
  zero times and said nothing.  The manual documents the first form.
  Both work now, with `of global` and `of newlist`; anything else after
  `of` is an error.
- `foreach x in "a b" c` took `"a` and `b"` as two elements.  A quoted
  string is one element.
- `areg` with collinear regressors returned coefficients with standard
  errors in the hundreds of thousands and return code 0.  It now omits
  by the rule above and says which variable went.
- New: `local n : word count ...`, `local w : word 2 of ...`.

### State of the comparison

`stata19.pins` holds 939 results, every one of them printed by Stata or
agreed with it.  `compare.do` prints 979; the 40 not yet confirmed are
blocks e8 and f9 and `g1.aw.*`.

Settled by run 3, from the list of things I was unsure of: `e(rmse_#)`
in `var` divides by T - K; the percentile rule gives Stata's
`e(thta_50)`; `_b[1.firm]` reads 0 for a base level; `reshape wide`
orders the new variables by j value; a failed `merge, assert()` returns
9; `xtreg, fe vce(cluster year)` returns 498 in both.

### Decisions that are yours

1. The collinearity rule is the best fit to four observations, not a
   documented rule.  If f9 comes back different, it changes again.
2. `e(df_m)` after `xtreg, fe` with `vce(robust)` or `vce(cluster)` is
   left at the number of slopes; only the classical case was observed.
   Block e8 asks.

## Fourth comparison with Stata (v1.6.70)

Run 4, StataNow 19.5 SE against tea 1.6.69, stopped a third of the way
through: 608 of the 979 results.  My mistake, in the do-file: a pin read
`e(theta)` after `xtreg, re` on an unbalanced panel.  In Stata that is a
matrix (the five numbers tea stores as `e(thta_*)`), `display` cannot
format it, and the line was not under `capture`.  Every pin that reads a
stored result is under `capture noisily` now, so one bad pin costs one
pin.

Of the 608 results reached, 593 agreed; 11 of the 15 differences are the
ARIMA estimates again.  The other four:

| Pin | tea 1.6.69 | Stata | Fix |
|---|---|---|---|
| `e8.fe_r.df_r` | 188 | 9 | `xtreg, fe vce(robust)`: tests on clusters - 1 df |
| `e8.fe_r.df_m`, `e8.fe_cl.df_m` | 2 | 1 | `e(df_m)` is one less than the number of slopes there |
| `e8.re_unbal.theta` | 0.8423 | a matrix | no scalar `e(theta)` for unbalanced panels |

### Clustered standard errors: the degrees of freedom

The first row is one instance of something tea had wrong everywhere.
With clustered standard errors Stata's t tests, confidence intervals,
model F, `test` and `lincom` use (clusters - 1) degrees of freedom, and
`e(df_r)` is that number.  tea used N - K.  Its standard errors were
right (they are confirmed pins) but its p-values and intervals were too
tight: with 10 clusters, `_cons` in `regress invest value capital,
vce(cluster firm)` has p = 0.066, where tea printed 0.038.

Changed in `regress, vce(cluster)`, `xtreg, fe` with `vce(robust)` or
`vce(cluster)`, and `areg, vce(cluster)`.  `e(rmse)` keeps N - K.  Under
a robust variance `xtreg, fe` no longer prints the F test that the panel
effects are zero, which is a classical test.

I am confident of the rule for `regress` and `xtreg`; Stata showed it
for `xtreg, fe vce(robust)` only.  Block e9 pins it for `regress`,
`areg` and `test` (34 pins).

### State of the comparison

`stata19.pins`: 951 results.  `compare.do` prints 1012; the 61 not
confirmed are the rest of e8 (4), e9 (34), f9 (21) and `g1.aw.*` (2).
Blocks f to i did not run this time; all of them except f9 and `g1.aw.*`
were confirmed in run 3 and are checked on every build.

### Decisions that are yours

1. `e(df_m)` after `xtreg, fe vce(robust)` is stored as slopes - 1
   because Stata returned 1 for two slopes.  One observation; e9 asks
   for one and three slopes.
2. `e(theta)` is now missing for unbalanced panels (it was the mean
   theta).  Use `e(thta_50)` or the others.
3. Still open from run 3: the collinearity rule (f9 has not run).

## Fifth comparison with Stata (v1.6.71)

Run 5, StataNow 19.5 SE against tea 1.6.70, went to the end: 1012
results, 988 agreed.  Of the 24 differences 11 are the ARIMA estimates,
one was a pin Stata cannot compute (a logit that does not converge
there; withdrawn), and 12 were real.  tea now reproduces all 12.

Confirmed by this run: the degrees of freedom under clustered standard
errors (all of block e9 except the items below), `e(df_m)` after
`xtreg, fe vce(robust)` for one, two and three slopes, `tabulate` with
aweights.

### `xtreg, fe` under a robust variance: `e(F)` and `e(rank)`

| Pin | tea 1.6.70 | Stata |
|---|---|---|
| `e9.fe_r.F`, `e9.fe_cl.F` | 28.4533 | 28.3096 |
| `e9.fe_r1.F`, `e9.fe_r3.F` | 25.5383, 28.5477 | 25.4099, 28.4028 |
| `e9.fe_r.rank` | 3 | 2 |

tea took the model F from the within regression, whose finite-sample
factor does not count the constant, and posted a variance whose factor
does.  The F is now the Wald statistic of the posted variance, which is
what `test` of all the slopes already returned.  `e(rank)` leaves the
constant out in this case, as Stata's does.

### Which collinear variable goes: the rule of v1.6.69 was wrong

Block f9 put 21 arrangements to Stata.  tea's rule (most variation left,
earlier on a tie) missed seven:

| Model | tea 1.6.70 omitted | Stata omitted |
|---|---|---|
| `regress invest capital value vc` and two other orders | `value` | `capital` |
| `regress invest e1 e2 e3`, `e3 e1 e2` | `e3`, `e2` | `e1` |
| `xtreg invest value capital vc, fe` and `re` | `capital` | `vc` |

Two things follow.

1. `xtreg` omits the later variable in the list (so does `logit`).
   That was v1.6.68's rule; v1.6.69 was wrong to take it away from them.
2. `regress` does not look at the order, and it does not look only at X.
   `e1` and `e2` are indicators of the same size, equally related to
   `e3`; any rule built on X'X that drops `e1` when it is listed first
   must drop `e2` when the names are swapped.  Stata drops `e1` in all
   four orders.  So its choice depends on the dependent variable.

Of the candidates tried against the 18 `regress` outcomes Stata has now
shown, two fit all 18: order the variables by their covariance with y
(or by the raw cross product x'y), largest first, and omit what the
earlier ones span.  Ordering by variance fits 14, by correlation 17, in
list order 9.  tea now uses the covariance for `regress` and `areg`, and
the list order for `xtreg` and the ML estimators.

This is an inference from 22 outcomes (18 for `regress`, 4 for `xtreg`
and `logit`), not Stata's documented algorithm,
and I would not have guessed it: it means `regress -y x z w` can omit a
different variable from `regress y x z w`.  Block f10 tests exactly
that, and tells the covariance from the raw cross product (shift y by a
constant: the first is unchanged, the second is not).

### Found on the way

- `ivregress` with collinear regressors returned coefficients of 1e12
  with z statistics in the millions and return code 0.  It now stops
  with return code 198 and names the variable.  (Stata would omit one;
  f10 asks which.)

### State of the comparison

`stata19.pins`: 1011 results.  `compare.do` prints 1029; the 18 not
confirmed are block f10 and four pins of f9 added with it.

### Decisions that are yours

1. Whether tea should imitate `regress`'s choice of the omitted variable
   at all.  The fit, residuals and predictions are the same whichever
   collinear variable goes; only the labeling of the coefficients
   differs.  Imitating it makes do-files that read `_b[capital]` after a
   collinear fit behave as in Stata; the price is a rule that depends on
   y and rests on inference.
2. `ivregress` refuses collinear regressors instead of omitting one.

## Sixth comparison with Stata (v1.6.72)

Run 6, StataNow 19.5 SE against tea 1.6.71: 1029 results, 1010 agreed.
Of the 19 differences 11 are the ARIMA estimates and 8 were real.  tea
now reproduces all 8, and `stata19.pins` holds all 1029.

### Which collinear variable goes: the rule of v1.6.71 was wrong too

v1.6.71 had `regress` and `areg` order the variables by their covariance
with the dependent variable.  Block f10 was written to test that, and it
failed:

| Model | tea 1.6.71 omitted | Stata omitted |
|---|---|---|
| `regress ny value capital vc` (ny = -invest) | `vc` | `capital` |
| `regress ny e1 e2 e3`, `regress ny e3 e2 e1` | `e3` | `e1` |
| `regress sy value capital vc, noconstant` (sy = invest - 1000) | `vc` | `capital` |
| `regress invest e1 e2 e3 value` | `e1` | `e2` |
| `areg invest value capital vc, absorb(firm)` | `capital` | `vc` |
| `ivregress 2sls invest capital vc (value = L.value)` | stopped, rc 198 | `vc` |

So the dependent variable has no part in it: `regress` omits the same
variable with y and with -y.  `areg` and `ivregress` omit the later
variable, like `xtreg`.

What does reproduce every `regress` outcome Stata has shown (26 of 26):

1. form the cross products of the regressors in deviations from their
   means (raw cross products with `noconstant`);
2. sweep the variables in one at a time, each time the one with the most
   left on the diagonal, the first in the list if two are exactly equal;
3. a variable with less than 1e-9 of its own sum of squares left is
   never swept in, and is the one omitted.

That is the rule of v1.6.69 ("most variation left"), which missed seven
outcomes.  What it missed was not the rule but the arithmetic.  With
`value`, `capital` and `vc = value + capital`, `vc` goes in first, and
then what is left of `value` is exactly minus what is left of `capital`:
the two diagonals are equal in exact arithmetic.  v1.6.69 treated them
as tied and took the first in the list.  Stata does not: it compares the
two floating-point numbers as they are, they differ in the last digits,
and the larger wins.  That is why its choice does not depend on the
order of the list, and why no rule stated in terms of the data explains
it.

tea therefore computes these sums the plain way, in double precision,
left to right, with no fused multiply-add (`collinear_sweep` in
`src/factor.c`).  The evidence that this is Stata's arithmetic and not
a coincidence:

- it gives 26 of 26;
- the same algorithm with the means or the cross products accumulated
  more accurately (compensated or extended-precision sums) gives 9 to
  19 of 26, and gets 8 of the existing pins wrong;
- the builds tried here agree with each other: gcc and clang, -O2 and
  -O3, with and without FMA instructions allowed, and WebAssembly.

26 outcomes are about six independent coin tosses, so this could still
be luck.  Block f11 settles it: 44 more `regress` models with exact
ties, on three datasets, with subsamples, weights and `noconstant`.  26
of them come out differently under extended-precision sums.  If Stata
agrees on (nearly) all 44, the arithmetic is right; if it agrees on
about half, there is nothing to imitate.  f11 also has cases where the
sums are exact (indicators of equal size, `year`, `firm` and their
sum), in which the first of the tied variables in the list should go
in and the answer should follow the order.

### `ivregress` omits a collinear regressor

It stopped with an error (v1.6.71) and before that returned nonsense.
Now one variable of each collinear set is omitted, with a note, and
reported with a coefficient of 0, as in Stata.  The endogenous
variables are taken first, then the exogenous ones as listed; that
order is an inference from one outcome (`vc` omitted above), and f11
has two more.  The omitted variable still takes part in the listwise
deletion (190 observations in the example, as in Stata) and leaves the
instrument list.

### Found on the way

- `predict double xb` created a variable named `double`, with no
  message.  A storage type before the name is now read and dropped
  (every number in tea is a double).
- `ivregress, small vce(cluster v)` used N - K degrees of freedom for
  its t statistics.  It now uses clusters - 1, as `regress`, `xtreg`
  and `areg` do, and `ivregress, small` posts `e(df_r)`.  Stata has not
  been asked about this one yet; f11 asks.

### State of the comparison

`stata19.pins`: 1029 results.  `compare.do` prints 1085; the 56 not
confirmed are block f11.

### Decisions that are yours

1. Whether tea should imitate `regress`'s choice at all.  It now rests
   on reproducing rounding error.  My position: keep it if run 7
   confirms f11, because then do-files that read `_b[capital]` after a
   collinear fit behave as in Stata at no cost; if f11 comes back
   mixed, replace it by the documented rule "largest first, the earlier
   in the list when two are equal to within 1e-9" and list the
   difference as a known one.
2. The outcomes have not been checked on Apple Silicon, where clang
   contracts multiplications and additions unless told not to.  The
   routine tells it not to; `make compare-test` on that machine would
   confirm.

## Seventh comparison with Stata (v1.6.73)

### The run itself

Run 7 printed 1085 results on each side, and `pins.py` reported 1034 in
agreement.  That count is about tea 1.6.71, not 1.6.72: the build had
been installed with `sudo make install`, which puts it under root's
home, and the `tea` on the PATH was still the old one.  The log shows
it (`f10.iv.rc` 198, `f11.predict_double.mean` missing).  Stata's side
of the run is unaffected, and it is what the pins record: where the two
logs agreed Stata's value is 1.6.71's, which can be regenerated, and
where they differed it is on the screen.  Against those values:

| | agree with Stata |
|---|---|
| tea 1.6.71 | 1034 of 1085 |
| tea 1.6.72 | 1071 of 1085 |
| tea 1.6.73 | 1072 of 1085 |

The 13 left for 1.6.73 are the 11 ARIMA estimates (recorded with
tol=1e-3) and one known difference that shows in two pins.

So that this cannot happen silently again: `compare.do` now starts by
printing `TEAVERSION` and `c(tea_version)`, and `pins.py` compares it
with the `VERSION` file of the checkout it is run from and warns when
they differ.

### Block f11: the arithmetic is Stata's, to one case

Block f11 asked 44 times whether tea's `regress` omits the variable
Stata's does when two have exactly as much left.

- 1.6.72 was right in 41 of 44, and in 23 of the 26 that come out
  differently under extended-precision sums.  By coincidence it would
  have been about half.
- The exact cases behaved as predicted: with four indicators of equal
  size the last one listed is omitted, in every order tried.
- `areg` omits the later variable (2 of 2), and so does `ivregress`
  with the endogenous variables taken first (2 of 2).
- `ivregress, small vce(cluster firm)`: `e(df_r)` is 9, clusters - 1,
  and the p-value of `lincom` agrees to ten digits.  `predict double`
  agrees.

The three misses, and what was done:

1. `regress invest value capital vc [aweight = value]`: Stata omits
   `capital`, tea 1.6.72 omitted `value`.  1.6.72 worked on the design
   multiplied by sqrt(w).  1.6.73 uses the weighted means and sums of
   w * dev * dev, with aweights scaled to add up to N as everywhere
   else.  That gives Stata's answer in all four weighted cases compared
   (two aweights, one fweight in f11; one aweight in f10).  Four is not
   many.
2. `regress invest value capital dvc` and `regress invest dvc capital
   value`, `dvc = value - capital`: Stata omits `dvc`, tea omits
   `capital`.  After `value` is in, the two candidates have
   13733005.489246342 and 13733005.489246428 left in tea's arithmetic,
   and Stata evidently has them the other way round.  With
   `noconstant` the two programs agree on the same variables.  None of
   the variants tried moves this case without breaking others: the mean
   as sum * (1/n), a refined or running mean, an exactly rounded mean, a
   correction term for the sum of the deviations, raw cross products
   with the constant swept first, one-pass provisional means, and the
   three ways of writing the sweep update score between 33 and 59 of the
   61 unweighted outcomes; what tea does scores 59.  It stays as a
   known difference (two pins, one decision).

### Found on the way

- `` `c(N)' ``, `` `c(k)' `` and `` `c(pi)' `` written as macros expanded
  to nothing (the expression forms `c(N)` etc. worked).  They expand to
  the value now.  Other `c()` names are still not known to tea and
  expand to nothing, as an undefined one does in Stata.
- `pins.py` showed `010` as `10`.  Pins that say which variables are
  omitted keep their leading zeros.

### State of the comparison

`stata19.pins`: 1083 of the 1085 results `compare.do` prints.  The two
missing are the known difference above.

### Decisions that are yours

1. The known difference.  My position: leave it.  One decision in about
   thirty goes the other way, the fits are identical, and the manual
   already says a do-file should not depend on which variable goes.
2. `c()` values tea does not have (`c(current_date)`, `c(pwd)`,
   `c(os)`, ...) expand to nothing, silently.  An error would be safer
   than an empty string; Stata itself gives an empty string for a name
   it does not know, so an error is a departure.  Not changed.

## Run 8, and unknown c() values (v1.6.74)

Run 8, StataNow 19.5 SE against tea 1.6.73, this time with the right
binary on the PATH: 1085 results, 1072 agreed, as predicted.  The 13
differences are the 11 ARIMA estimates (tol=1e-3 in `stata19.pins`) and
the known difference `f11.dvc.a`, `f11.dvc.b`.  Nothing new.

Changed in v1.6.74, by decision: a `c()` value tea does not have is an
error, where Stata gives an empty string (see "Stricter than Stata, on
purpose" above).

- `` display "`c(os)'" `` stops with code 198 and names the value.  The
  same in every place macros are expanded: a command line, an `if`
  condition, a `foreach` list, a `forvalues` range, a `by` prefix.  `capture` catches it like any other error.
- `display c(os)` was already an error, but said "variable os not
  found" (code 111).  It now says what is wrong (code 198).
- An option that happens to be called `c()` is not affected.

### Decision that is yours

The values a Stata do-file is most likely to ask for could be given
instead of refused: `c(current_date)`, `c(current_time)`, `c(pwd)`,
`c(os)`, `c(dirsep)`.  Their formats are documented and they are a few
lines each.  Not done: you asked for the error, and which of them tea
should have is yours to say.

## Five more c() values (v1.6.75)

`c(current_date)`, `c(current_time)`, `c(pwd)`, `c(os)` and `c(dirsep)`
are supplied instead of refused, in expressions and as macros.

| | tea gives | |
|---|---|---|
| `c(current_date)` | `10 Dec 2026` | day in two columns: ` 5 Dec 2026`, with a blank in front, before the 10th; English month names whatever the locale |
| `c(current_time)` | `14:03:22` | local time, 24-hour |
| `c(pwd)` | the working directory | |
| `c(os)` | `Unix`, `MacOSX`, `Windows` | the browser build says `Unix` |
| `c(dirsep)` | `/` | |

Not yet compared with Stata; block j1 of `compare.do` asks (10 pins, on
the shape of the values, since date, time and folder change from run to
run).  The date itself is compared another way: `compare.do` prints
`CURRENTDATE` and the date at the top of each log, and `pins.py` says
whether the two logs agree.  The blank in front of a one-digit day is
from memory of Stata's behavior and cannot be confirmed by a run made on
the 10th or later.

Also fixed: `` `c(`name')' ``, the name of the value coming from another
macro, expanded to nothing even for a value tea has.

### Decisions that are yours

1. `c(os)` in the browser build: "Unix" (do-files that branch on the
   system then take the Unix branch, which is the one that works there).
2. `c(dirsep)` is "/" on every system, Windows included if tea is ever
   built there; Stata takes "/" in paths on Windows too.

## Run 9, a clean-up, and three silent losses of data (v1.6.76)

Run 9, StataNow 19.5 SE against tea 1.6.75: 1095 results, 1082 agreed.
The 13 others are the 11 ARIMA estimates and the known difference
`f11.dvc.a`, `f11.dvc.b`.  Block j1, the `c()` values of v1.6.75, agreed
10 of 10, and both logs carried the same `c(current_date)`.
`stata19.pins` now holds 1093 results.

### `import delimited` and `import excel` rewrote text columns

A column was read as numbers until the first cell that was not one, and
the cells already read were then written back *from the numbers*:

| in the file | tea up to 1.6.75 | Stata, and tea now |
|---|---|---|
| `001`, `002`, `A01` | `1`, `2`, `A01` | `001`, `002`, `A01` |
| `02138`, `10001`, `N/A` | `2138`, `10001`, `N/A` | `02138`, `10001`, `N/A` |
| `123456789012`, ..., `x9` | `1.23457e+11`, ..., `x9` | `123456789012`, ..., `x9` |
| `1.50`, `2`, `y` | `1.5`, `2`, `y` | `1.50`, `2`, `y` |

No message.  Any identifier column (ISO numeric codes, zip codes, FIPS,
long IDs) with one non-numeric entry further down was damaged this way,
and a `merge` on it then quietly matched nothing or the wrong rows.

Now a column is numeric if every non-empty cell is a number and a
string otherwise, with every cell as it stands in the file.  When text
turns up in a column after numbers have been read into it, the file is
read a second time with that column a string from the first row.

Along with it:

- What counts as a number: sign, digits, decimal point, exponent,
  blanks around.  `inf`, `nan`, hexadecimal and numbers too large for a
  double made a numeric cell before (strtod takes them); a column
  holding one is now text.
- `import excel`: a text cell of a workbook makes its column a string
  even when it looks like a number (`004` typed as text stays `004`).
  The native .xlsx reader knows the cell types; they were lost on the
  way to the loader.
- More than 512 columns: the 513th onward were dropped without a
  message.  There is no limit now.
- A row with more fields than the header: the extra fields were
  dropped.  They now make new variables (`v3`, `v4`, ...), unless they
  are empty.
- String columns from an import had the numeric display format
  `%9.0g`; they have `%9s`.

Block k of `compare.do` (44 pins in tea) puts these questions to Stata: which
columns are text, what is left in them, whether a quoted `"7"`, a blank
beside the digits, a lone period or `NA` make a column text, ragged
rows, and a workbook column of text numerals.  tea's answers to the
doubtful ones (quoted numbers are numbers; a lone period makes the
column text) are guesses until that run.

### `export delimited` and `export excel` cut long strings

A string longer than 2099 characters lost its tail in the exported
file, without a message.  It is written whole.

### KNOWN_BUGS.md checked against the binary

Three of the six "known limitations" had stopped being true (conditional-likelihood
ARIMA, MA standard errors, `xtreg, be` on unbalanced panels) and are
listed there as retired; the list of functions tea lacks said it had no
`normal()` or `runiform()`, which it has had for a long time, and is now
the list of what an attempt actually refuses.

Found while checking: a bare `xtset` or `tsset` with nothing set printed
nothing and returned 0.  It is now an error (459 and 111), so
`capture xtset` followed by `if _rc` works as a test of whether the
panel is declared; with the panel set, the bare command prints the
panel variable as well as the time variable.

## Types, truth, and text that was cut (v1.6.77)

Four more things tea did without saying so.  None came from a Stata run;
they were found reading the code after the import bug of v1.6.76, and
block l of `compare.do` (51 pins) puts them to Stata.

### A string where a number is needed, and the other way round

The evaluator read a string as missing wherever it expected a number.

| command | tea up to 1.6.76 | Stata, and tea now |
|---|---|---|
| `keep if code > 0`, `code` a string | every row kept | type mismatch, r(109) |
| `drop if id == "A1"`, `id` a number | nothing dropped | r(109) |
| `gen z = name - 1` | all missing | r(109) |
| `gen k = strlen(year)`, `year` a number | all missing | r(109) |
| `replace x = "a"`, `x` a number | x set to missing | r(109) |
| `replace s = 1`, `s` a string | changed | r(109) |
| `keep if name` | every row with a name kept | r(109) |
| `gen z = cond(x, "a", 2)` | mixed | r(109) |

The types are known before anything is evaluated, so the check is made
on the parsed expression (`type_of` in `src/parse.c`): literals,
variables, each operator, and 101 functions with the types of their
arguments.  A mismatch stops the command before it touches the data.  A
function not in the table is left alone.

`"ab" * 3` is not a mismatch: it is `ababab`, Stata's string
duplication, which tea did not have (it gave missing).

### A missing value as a condition

In Stata a condition holds when it is not 0, and missing is not 0.  tea
counted missing as false, everywhere:

| | tea up to 1.6.76 | Stata's rule, and tea now |
|---|---|---|
| `keep if x`, `x` missing | row dropped | row kept |
| `. & 1` | 0 | 1 |
| `. \| 0` | 0 | 1 |
| `!.` | missing | 0 |
| `cond(., a, b)` | b | a |
| `cond(., a, b, c)` | b | c |
| `if x[1] {` with `x[1]` missing | block skipped | block run |

Comparisons were already right (`x > 5` is true for missing `x`).  This
one is changed on Stata's documented rule and has **not** been confirmed
by a run; block l1 asks.  It is one line in each of five places if it
has to go back.

### Text cut to fit

| | was cut at | now |
|---|---|---|
| the value of a local or global macro | 2,047 characters | no limit |
| a string literal in an expression | 255 characters | no limit |
| a command | 4,095 characters; 2,047 for the list, the `if` and the options each | the same limits, but an error (198) instead of a cut |
| `` `: word count ...' `` written inside a line | expanded to nothing | an error (198); `local n : word count ...` works as before |

A cut `keep` kept fewer variables than were named, and a name cut in the
middle could match another variable as an abbreviation.  A macro holding
the names of 300 countries was cut after about 140.

Stata has no such limit on a command.  tea's stays for now because the
pieces are copied into fixed fields in many places further down; raising
it means going through all of them.

### Decisions that are yours

1. Missing as true: changed before Stata was asked, on the strength of
   the documented rule.  If you would rather wait for block l1, say so
   and it goes back.
2. The length limit on a command (4,095 characters) is now loud but
   still there.  Removing it is an audit of every fixed buffer between
   the parser and the commands: worth doing before the replication runs
   into it, but not small.
3. The same audit would cover option values copied into small buffers
   (`keepusing()`, `by()`, `absorb()` with a long list).  Not looked at
   yet.

## Tenth comparison with Stata (v1.6.78)

Run 10, StataNow 19.5 SE against tea 1.6.77: 1193 results, 1175 agreed.
Apart from the 11 ARIMA estimates and the known difference
`f11.dvc.a`, `f11.dvc.b`, there was one real difference, and four pins
that only Stata printed.

### What the two new blocks said

Block l, the changes of v1.6.77 that had gone in before Stata was asked:
51 of 51.

- A missing value as a condition is true: `count if f`, `!f`,
  `cond(f, 1, 0)`, `cond(f, 1, 0, 9)`, `f & 1`, `f | 0`, a block `if`,
  `keep if f`, all as tea now has them.
- The 34 expressions mixing strings and numbers: Stata's return code
  equals tea's for every one (109 for the 30 mismatches, 0 for the
  rest), string duplication included.
- A macro of 900 words, 4,391 characters, as a string literal.

Block k, how `import` types its columns: 42 of 43.

- Confirmed: a text column keeps its cells as they stand (`001`,
  `02138`, a 12-digit identifier, `1.50`); a quoted `"7"` is a number;
  blanks beside the digits do not matter; `1e3` is a number; `NA`,
  `inf` and `nan` make the column text; a row longer than the header
  makes `v3`, `v4`; a short row gives missing values; a workbook column
  of text numerals stays text.
- Wrong: **a period by itself**.  tea 1.6.76-77 made such a column
  text; in Stata it is a missing value and the column stays numeric.
  Fixed.

### `display` with a format of the wrong kind

Two pins read `display %21.15g` of what turned out to be a string in
Stata too.  Stata printed the string; tea stops with code 120 ("is a
numeric format, and the value is a string").  The two pins now use no
format, and block k4 asks Stata directly what it does with a numeric
format on a string and a string format on a number.  Not changed in
tea: see the decision below.

### State of the comparison

`stata19.pins`: 1189 of the 1195 results `compare.do` prints.  The six
others: the known difference (2), the two rewritten pins, and two of
k4.

### Decision that is yours

`display %9.2f "abc"` is an error in tea and, by run 10, not in Stata.
It is a difference that is not on the list of deliberate ones, so by
rule 3 it is either a bug or the third entry.  My position: follow
Stata once k4 has shown what it prints.  Nothing is at stake but a line
of output, and the list should stay short.

## A paper's do-files, run whole (v1.6.79)

The do-files and raw data of a working paper (four import scripts,
thirteen analysis scripts, about 1,500 statements) were run through tea
as they stand, paths aside.  This section lists what stopped them or
came out wrong, and what tea does now.  Regression test
`96_replication_gaps`; block m of `tools/compare/compare.do` puts the
same questions to Stata (92 pins, not yet run there).

### Wrong results that were printed without a message

- **`xtreg` without `fe`, `re` or `be` ran fixed effects.**  In Stata it
  is random effects.  A table with five such columns came out as five
  within regressions, the time-invariant dummies shown as omitted.  tea
  now runs random effects; two of the three options together are an
  error (198).
- **`xtreg` after a `sort`.**  The panel commands took every run of rows
  with the same panel value for a panel: after `sort invest`, `xtreg`
  on the 10 firms of Grunfeld's data reported 131 panels.  The panel
  and time-series commands now put the rows back in panel and time
  order first and say so: `(data sorted by firm year, the order xtset
  declared)`.
- **`e(sample)` did not follow the rows.**  After `sort`, or `drop if`,
  it was true for whatever rows had moved into the places of the
  estimation sample, and `predict ... if e(sample)` filled those.  The
  flags now move with the rows; after `use`, `clear`, `restore`,
  `merge`, `reshape` or `collapse` there is no estimation sample:
  `e(sample)` is 0, and `predict, u` and `margins` say that the data
  the model was estimated on are no longer in memory.
- **`outreg2` ignored `keep()`, `drop()` and every option it did not
  know**, and dropped the rows of a table after the 256th.  A table
  asked for with `keep()` listed all coefficients, 346 country trends
  among them, until it ran out of rows.  `keep()`, `drop()`, `nocons`,
  `noaster`, `nor2`, `noobs`, `nonotes` and `adec()` are now acted on,
  any other option is an error (198), and there is no limit on rows,
  columns or text.
- **`duplicates` and `isid` compared the first 159 (127) characters of a
  string.**  Two long strings with the same beginning were one value:
  `duplicates drop` could drop rows that were not duplicates.  They
  compare the whole string.
- **`` `r(mean)' `` and `` `e(cmd)' `` expanded to nothing**, as an
  undefined macro does.  They expand to the stored result.
- **`global name : word count ...`** stored the text `: word count ...`.
  It stores the result; a function tea does not have is an error.
- **`list` under `%12.0g` or `%12.0fc`** (the formats Stata gives to
  `long` and `double` variables, and to numbers with commas) printed
  `2e+03` for 2000 and `1234567c`.  It prints `2000` and `1,234,567`.
- **`list, noobs`** printed the observation numbers.
- **`drop` or `keep` of variables** wrote past the end of a 4,096-byte
  array in a dataset with more variables than that.
- **`xtreg, fe` or `re` with robust or clustered errors and more than 64
  regressors** (country-specific trends, for one) wrote past the end of
  a 64-entry array on the stack while computing the model F.  Found by
  running the scripts under the address sanitizer; the coefficients and
  standard errors printed were not affected in the runs compared.

### What stopped a script, and runs now

- `///` at the end of a line inside `{ }`.
- `rename` with an abbreviated old name, alone or in `rename (a b) (x y)`.
- `duplicates tag varlist, generate(new)`.  `duplicates drop varlist`
  now needs `force`, as in Stata, and takes it (it was refused).
- `label define name ..., replace | modify | add`.  Without one of
  them, defining a set that exists is an error (110), as in Stata; tea
  used to merge into it.
- `ipolate y x, generate(new) [epolate]`, with `by:`.
- `graph export`.  tea draws SVG.  `graph export f.svg` writes the last
  graph (or `name(NAME)`); for `f.png` or any other format it writes
  `f.svg` and prints a note saying so.
- `` `: variable label x' `` and the other extended macro functions
  that read something, inside a line and for `local` and `global`:
  `variable label`, `value label`, `label`, `type`, `format`,
  `sortedby`, `word count`, `word # of`, `length`, `display`.
- `list` with `abbreviate()`, `clean`, `noheader`, `separator()`,
  `sepby()`.
- `xtset` lost by any `drop` of a variable: the declaration is now kept
  by name and lasts through `drop`, `sort`, `rename`, `order` and
  `merge`.  `xtset` alone returns `r(panelvar)` and `r(timevar)`.
- `xtreg` straight after `use`: the `xtset` of a `.dta` file is read,
  from Stata's characteristics (formats 113 to 115 and 117 to 119) and
  from files tea wrote.
- `xtsum`.
- `pwcorr` with `if`, `in`, `sig`, `obs`, `star()`, `print()`.
- `ssc install pkg, replace` and `net install` (skipped, with a line
  saying so; the options were an error).
- `type file`.
- `use` of a file that is not there said "Unable to open file"; it
  names the file (601).

### `outreg2`: the table

Compared with a table the paper's own Stata run had written.  tea's
file now has the same rows in the same order: the column numbers, the
titles (a comma in `ctitle()` starts a new line of the title),
`VARIABLES` and, with `label`, `LABELS`; the coefficients with the
constant last; `Observations` with thousands separators, `R-squared`,
`Number of <panel variable>`; the `addtext()` rows, then the
`addstat()` rows (a whole number as it is, anything else to three
significant digits, or `adec()` decimals); "Standard errors in
parentheses", the legend of the stars, the notes.  Interactions are
named factor first (`1.post#c.x`), as Stata names them, in the table
and in `keep()`.

### Known differences that remain

- With `excel`, outreg2 itself writes two files, a `.txt` and an XML
  `.xls`.  tea writes one tab-separated file under the name given.
- A `.dta` file tea writes carries its `xtset` as a note; Stata does not
  read it as an `xtset`.
- `` `: type x' `` is `double` for every numeric variable.
- Not in tea, and each stops a script loudly: `eststo`, `estpost`,
  `estadd`, `esttab`, `matrix`, `estat`, `hausman FE RE, sigmamore`,
  `input`, and the user-written `xtserial`, `xtcd2`, `xtscc`.
- Stored results keep 10 significant digits (see `KNOWN_BUGS.md`).
- `reshape long` of the World Bank extract (25.8 million rows, four
  string columns) needs more than 7 GB: each string cell is its own
  allocation.

### Not yet confirmed in Stata

Written from Stata's documented behavior and, for outreg2, from a table
it wrote; block m will show.  The ones I am least sure of: `ipolate`
where several rows share an `x` (tea: their mean, for all of them); the
between standard deviation of `xtsum` on an unbalanced panel (tea:
deviations of the panel means from the overall mean); which pair
`pwcorr` returns in `r(rho)` with three variables (tea: the first two);
the leading blanks of `` `: display %6.2f x' ``; whether `collapse` and
`reshape` end an `xtset` (tea: they do).

### Decisions that are yours

1. `xtreg` with no estimator named is now random effects, as in Stata.
   The manual said fixed effects was tea's default.  The other way to
   end the difference is to make the bare command an error.
2. The panel commands re-sort the data, for good, when the rows are out
   of panel order, and print a line.  Stata's `xtreg` runs on unsorted
   data and leaves the order alone.  Sorting for the command and
   undoing it afterwards is possible (`e(sample)` now follows the
   rows).
3. `graph export f.png` writes `f.svg` and a note.  An error would be
   stricter.
4. `outreg2 ..., excel` writes one tab-separated file, not `.txt` plus
   XML `.xls`.
5. A `.dta` written by tea could carry Stata's own `xtset`
   characteristics if tea wrote that part of the file itself, after
   ReadStat.  I have no Stata file to check the bytes against; with one
   it is a day's work.

## Eleventh comparison, and the paper's own output (v1.6.80)

Two checks: the eleventh run of `tools/compare/compare.do` in Stata,
against tea 1.6.79, and the paper's scripts rerun on the data Stata
itself had used (the Haver extract and the merged file Stata saved),
with tea's output set beside the files Stata wrote.

### Against the paper's files

- **Import.**  tea's merged file from the first import script has the
  same 8,536 rows as Stata's and the same values in all 55 variables
  they share.  The World Bank part (an Excel sheet of 403,256 rows,
  `reshape long`, `reshape wide`, `merge`) gives Stata's values in all
  223 columns, 705,873 numbers, one year late: the workbook in the
  archive has no
  `Included` column, so the script's `foreach v of varlist F-BQ`
  starts at 1961 and calls it 1960.  That is the script and the
  workbook, in either program.  (The reshape was run with two of the
  four string columns dropped first: as written it needs more memory
  than the test machine has.)
- **The regression table** (`tfr_models`, 8 models, 460 cells).  tea
  1.6.79: 445 cells the same.  The 15 others were in the four
  random-effects models with `ae` and `emde`, which do not vary within
  a country.  tea 1.6.80: 460 of 460.
- **Summary statistics** (17 variables by three country groups: mean,
  standard deviation, N; 153 cells): 153 the same.
- **The two headline coefficients** of the post-2019 dummy, -0.036 for
  all countries and -0.052 for advanced economies: the same.

### What was wrong

- **`xtreg`: a regressor the within regression omits took a degree of
  freedom.**  The residual degrees of freedom were N - n - (regressors
  listed), not N - n - (regressors estimated).  Under `fe`, adding a
  variable that is constant within panels changed sigma_e, every
  standard error and F.  Under `re`, where such variables are what the
  model is for, sigma_e was too large, theta with it, and every
  coefficient moved in the third or fourth digit.  Now the omitted
  regressors are not counted.  The comparison kit had no such model;
  block n2 has.
- **`xtreg` with no residual degrees of freedom left** now stops with
  code 2001 after the omitted regressors are known (it counted the
  listed ones, and stopped models that had enough).

### Run 11

1265 of the 1283 results Stata reached agreed.  Stata did not reach the
end: a comment line of `compare.do` had the continuation mark in it,
Stata took the `foreach` line after it as part of the comment, and
stopped at the closing brace.  `pins.py` now says so when a log lacks
the last pin.

Confirmed (blocks m1 to m7, 77 results, and m8 but for one number):
`ipolate`, with `by:`, with
`epolate`, and with several rows at one `x` (their mean); `duplicates
tag`; `duplicates drop varlist` without `force` is an error; long
strings in `isid` and `duplicates`; `label define` (110 when the set
exists; `add`, `modify`, `replace`); the extended macro functions
inside a line, the leading blanks of `: display` among them;
`` `r(N)' `` and `` `e(cmd)' ``; `xtset` through a sort, a dropped
variable and a rename; `xtreg` with no estimator named is random
effects; `e(sample)` after `sort` and `drop`; `xtsum` but for one
number; `pwcorr` with `if`, and its `r(rho)` with three variables (the
first two).

Different, and changed in tea:

- **`xtsum`, between standard deviation, panel with holes.**  Stata's
  is the standard deviation of the panel means (about their own mean).
  tea took deviations from the overall mean.
- **`display` with a format of the wrong kind** (block k4).  Stata sets
  the format aside: `display %9.2f "abc"` prints `abc`, `display %9s 5`
  prints `5`.  tea stopped with code 120; it now does as Stata does.
- **A comment line with the continuation mark.**  `* text ///` runs on:
  the next line is comment too.  tea ended the comment at the end of
  its line.  It now reads it as Stata does.  (Whether `// text ///`
  runs on as well is pin n1.slash.cont; tea says no.)
- **`.5` under `%g`.**  `display %21.15g .93` is `.93` in Stata and was
  `0.93` in tea.  Seen because one pin printed two values and was
  compared as text.

Found on the way:

- A continued line that begins with `*` (`gen y = a ///` then `* b`)
  was dropped as a comment.  It is a product.
- `tabstat`: the count of a variable with no observations was shown as
  missing.  It is 0, and so is the sum.
- `outreg2`: in an interaction whose factor appears at every level
  (`ae#c.x`), Stata marks the lowest level as the base, `0b.ae#c.x`.
  The table does too; `keep()` takes either spelling.

Still different: the 11 ARIMA results within their tolerance, and the
one known difference in which of three collinear regressors is omitted.

### State of the comparison

`stata19.pins`: 1284 of the 1325 results `compare.do` prints.  Not
there: blocks m9, m10 and n (39), and the known difference (2).

### Not tested yet

The file Stata saved (`WEO_and_WB.dta`) carries no `xtset`: it has no
characteristics at all.  The reading of Stata's own `xtset` from a
`.dta` file is therefore still tested only on files built here from the
published layout.  Block m10 will test it once a run reaches it.

### Decisions that are yours

1. `display` with a format of the wrong kind follows Stata, as I said I
   would do once k4 had shown what Stata prints.  Say so if you want
   the error back; it would then be the third entry of "Stricter than
   Stata, on purpose".
2. A comment that ends in the continuation mark takes the next line.
   It is what Stata does and it is a trap (it cost run 11 its last two
   blocks).  tea could warn when the line taken looks like a command.
   I left it silent, as in Stata.

## Seven rulings (v1.6.81)

Decisions by the author on the open points of v1.6.79 and v1.6.80, and
what each changed.

1. **Stored results keep the double.**  `r()`, `e()`, `_b[]` and
   `_se[]` were kept as text with 10 significant digits (104 places in
   the estimators and commands).  They are kept with 17, which gives
   the double back exactly.  `generate z = (x - r(mean)) / r(sd)` now
   agrees with the same computation from `egen` to the last bit that
   matters (the test asks for 1e-14), where it agreed to about 1e-10.
   A number written into a macro (`local t = 1/3`, `` `=2/3' ``,
   `` `r(sd)' ``, a scalar read as `$name`) gets 16 significant digits
   and no zero before the point, as Stata writes it:
   `.3333333333333333`.  It had 10.  All 1,280 results confirmed in
   Stata still agree; three test outputs changed, two in a last digit
   and one `0.93` that is now `.93`.
2. **`display` with a format of the wrong kind is an error again**
   (120).  It is the third entry of "Stricter than Stata, on purpose".
   v1.6.80 had followed Stata.
3. **A comment that takes the next line says so.**  `* text ///` runs
   on into the next line, as in Stata.  When that line is not blank
   and not itself a comment, tea prints a warning with the line number
   and the line.  Stata prints nothing.
4. **The panel commands leave the rows where they were.**  When the
   rows are not in panel order, `xtreg`, `xtivreg`, `xtabond`,
   `xtsum`, `xtdescribe`, the time-series commands, and `predict`
   after any of them, put the rows in order for their own work and
   put them back when done.  v1.6.79 and v1.6.80 sorted the data for
   good and printed a line.  `e(sample)` follows the rows both ways.
   Found while testing: `predict, u` after `xtreg` gave wrong panel
   effects when the rows had been sorted since the estimation; it was
   not covered by the v1.6.79 fix and is now.
5. **`graph export` to anything but SVG is an error** (198), and no
   file is written.  v1.6.79 and v1.6.80 wrote `name.svg` and a note.
6. **`outreg2 ..., excel` writes the two files outreg2 writes**: the
   tab-separated table as `NAME.txt` and an XML spreadsheet under the
   name given when it ends in `.xls` or `.xml`, else `NAME.xml`.
   Checked against the pair the paper's Stata run had written: the XML
   file is the same byte for byte, and the text file the same but for
   the line ends (CR LF from Windows).  Without `excel` the file named
   is the tab-separated table, as before.
7. **`xtreg` with no estimator named is random effects** (v1.6.79,
   confirmed by run 11); the manual and the help say so.

### Also new

- `return list` and `ereturn list`.
- `egen double newvar = ...` (and `float`, `long`, `int`, `byte`): the
  storage type was taken for the name and refused.

### Limits that come with ruling 4

`in` and `_n` count rows in the order on screen.  In a panel or
time-series command run on rows that are not in panel order they would
count in the working order instead, so they are refused there (code 5)
with a line saying to sort first.  Stata takes them.

### What the rulings do to the paper's scripts

`residual_plot.do` now stops at `graph export "residual_plot.png"`.
Change the name to `.svg`, or convert the file outside tea.

### Not yet confirmed in Stata

Blocks m9, m10, n (v1.6.80) and o (this release): 73 results.  Block o
asks three things I could not settle from the documentation: the
digits of a number in a macro for very small and very large values
(o1); what `display` prints with no format (o2: tea shows 10
significant digits and a zero before the point, Stata fewer and no
zero; tea will follow once the pins are in); and that Stata leaves the
rows alone and takes `in` (o3).

### Decisions that are yours

1. `display` with no format: follow Stata once o2 shows its rule?  My
   position: yes.
2. `in` and `_n` in a panel command on unsorted rows: refused now.
   They can be made to work (mark the rows before sorting).  Say if it
   matters.
3. `outreg2` without `excel` and a name ending in `.xls`: tea writes
   the tab-separated table under that name, as it always has.  I have
   no outreg2 output of that case to compare with.

## Twelfth comparison (v1.6.82)

Run 12, against tea 1.6.81: 1359 results, 1329 agreed, and Stata
reached the end of the do-file.

### Confirmed

- Block m9 (a continued line inside a block; `rename` with an
  abbreviated name).
- Block n, 33 of 33.  A `*` comment with the continuation mark on it
  takes the next line; a `//` comment with the mark does not.  A
  continued line that begins with `*` is a product.  `xtreg, fe` with a
  regressor that does not vary within panels: the standard errors,
  sigma_e, F and the degrees of freedom of the model without it.
  `xtreg, re` with such a regressor on a panel with holes: the
  coefficients, their standard errors, sigma_u, sigma_e, rho.  `.5` under
  `%9.0g`.
- Block o: the digits of a number written into a macro for all but
  very small values; that the panel commands and `predict` leave the
  rows where they were, with `e(sample)` on the right rows; `egen
  double`.

### Different, and changed in tea

- **`display` with no format.**  Stata prints under `%10.0g`, and the
  twelve results of block o2 that differed give its rule for `%w.0g`:
  at most w - 1 characters; plain notation with w - 2 significant
  digits while the number is between 1e-4 and 1e(w-2), fewer when zeros
  after the point take the room (`.00033333`), no zero before the
  point; outside that range `d.ddde+XX` with the digits that fit, four
  under `%10.0g` (`3.333e-06`, `1.235e+08`).  tea printed ten
  significant digits and `0.5`.  It follows the rule now, in `display`
  with no format, in `%w.0g` formats given to `display` and to `list`,
  in `scalar list`, `return list` and `ereturn list`.
- **A small number in a macro.**  The same rule under `%18.0g`:
  `3.33333333333e-06`, twelve digits, where tea wrote sixteen.
- **`in` and `_n` in a panel command when the rows are not in panel
  order.**  Stata takes them; v1.6.81 refused them (code 5).  tea marks
  the rows they pick before it sorts and gives the command the marker
  in their place, so they count the rows the user sees.

One result differed in the sixteenth digit, `e(rmse)` written into a
macro (`94.40840333225503` and `94.40840333225498`): the last bit of a
sum.  It is compared as a number now.

Fifteen test outputs changed with the `display` rule, each a number
that now shows eight digits and no zero before the point.

### How close the two programs are

With stored results at full precision (v1.6.81) the logs can be
compared more tightly than before.  At a tolerance of 1e-10 instead of
1e-7, eleven more results differ: three of ARIMA, and eight in blocks
f6 to f8, the iterated maximum-likelihood estimators.  Everything else
that is a number agrees to ten digits.

### Still different

The 11 ARIMA results within their tolerance; which of three collinear
regressors is omitted (2); `display` with a format of the wrong kind,
on purpose (block k4).

### State of the comparison

`stata19.pins`: 1353 of the 1381 results `compare.do` prints.  Not
there: block o5 (18) and four pins of o3, new in this release; the
known difference (2); two pins of k1 rewritten after run 10; k4 (2).  Block m10 (the `xtset` of a file Stata
saved) has Stata's half: its file was written in run 12, and tea reads
it on the next run.

### Not yet confirmed in Stata

Block o5 holds tea's reading of the rule where run 12 did not reach: a
whole number of nine and of ten digits (tea writes out nine, as
`123456789`, and switches at ten); 1/30000; a number that rounds up
across a power of ten; exponents of three digits; `%9.0g`, `%12.0g`
and `%8.0g` given explicitly.

### Decisions that are yours

1. `display` with no format now follows Stata, the position I gave
   with v1.6.81.  It changes what many do-files print (eight digits,
   not ten).  If you would rather keep tea's ten digits it becomes an
   entry of "Stricter than Stata, on purpose", though it is not
   stricter, only different.
2. `in` and `_n` in a panel command on unsorted rows work now, as in
   Stata.

## Thirteenth comparison (v1.6.83)

Run 13, against tea 1.6.82: 1382 results, 1360 agreed.

### Confirmed

- **tea reads the `xtset` of a file Stata saved** (block m10).  Until
  now the reader had been tested only on files built from the
  published layout.
- `in` and `_n` in a panel command on rows that are not in panel order:
  the same estimates as Stata.
- Twelve of the eighteen edges of the general format (block o5): a
  whole number of ten digits, 1e10, a negative fraction, a number that
  rounds up across a power of ten, exponents of three digits, and
  `%9.0g`, `%12.0g`, `%8.0g` given explicitly.

### Different, and changed in tea

The other six edges, which complete the rule for `%w.0g`:

- **A whole number has no rule of its own.**  `display 123456789`
  prints `1.235e+08` in Stata and `display 1e8` prints `1.000e+08`;
  in a macro, a whole number of seventeen digits is
  `1.23456789012e+16`.  tea wrote whole numbers out when they fitted.
- **Plain notation goes down to 1e-5**, not 1e-4: `display 1/30000`
  is `.00003333`, and in a macro `.0000333333333333`.  It is where
  plain notation would start to show fewer digits than the other.

So: plain notation when the decimal exponent is from -5 to w - 3,
`d.ddde+XX` otherwise, w - 1 characters at most.  All 31 results of
blocks o2 and o5 are reproduced.

### One pin was wrong

`o3.in.moved` reported ten rows moved by `xtreg ... in 1/120` in Stata
and none in tea.  The do-file had sorted by `invest` a second time, and
`invest` has ten tied values: Stata orders ties at random, tea keeps
them as they were.  Neither program's `xtreg` moved anything (pin
`o3.moved`, confirmed in run 12).  The sort now names `firm` and `year`
too.

### Still different

The 11 ARIMA results within their tolerance; which of three collinear
regressors is omitted (2); `display` with a format of the wrong kind,
on purpose (2).

### State of the comparison

`stata19.pins`: 1374 of the 1385 results `compare.do` prints.  Of the
eleven not there, six are the three standing differences above and two
pins of k1 rewritten after run 10; five are new or rewritten in this
release.

### Not compared

`return list` and `ereturn list` show a number as `display` does
(`r(mean) =  145.95825`).  The examples in Stata's manuals show about
sixteen digits there.  A listing is not a pin, so the comparison has
not reached it; with this release a count of nine digits is listed as
`1.235e+08`.

### Rulings

`display` with no format stays as Stata has it.  The nine-digit whole
number follows Stata.

## Fourteenth comparison (v1.6.84)

Run 14, against tea 1.6.83: 1388 results, 1371 agreed.  Nothing new
differed.

### Confirmed

- The rewritten pin of block o3: no row moves when a panel command is
  given `in` or `_n` on rows out of panel order.
- The last four edges of the general format: a whole number of sixteen
  digits in a macro is written out, 1/300000 under `%18.0g` is
  `3.33333333333e-06`, `display -123456789` is `-1.235e+08`,
  `display -12345678` is `-12345678`.
- The two pins of block k1 rewritten after run 10.

So the rule for `%w.0g` in the v1.6.83 section has no open edge left.

### Changed in tea

- **`return list` and `ereturn list` show sixteen digits** (`%18.0g`,
  the format of a number written into a macro), by ruling.  They showed
  ten characters, as `display` does, so that from v1.6.83 a count of
  nine digits was listed as `1.235e+08`.

### What sixteen digits show

A sum in tea can differ from the exact one in the last digit or two:
the 200 values of `invest` in the Grunfeld data add up to 29191.65 to
the cent, and tea lists `r(sum) =  29191.64999999998`.  Block o6 (nine
pins, compared as text) asks Stata what it prints for that and for the
mean, the variance, the standard deviation, R-squared and the root
MSE.  Until it has run, tea's summation is left as it is.

### Still different

The 11 ARIMA results within their tolerance; which of three collinear
regressors is omitted (2); `display` with a format of the wrong kind,
on purpose (2).

### State of the comparison

`stata19.pins`: 1381 of the 1394 results `compare.do` prints.  Not
there: which regressor is omitted (2), the `display` format (2), and
block o6 (9).

## Building on another machine (v1.6.85)

No change to any result.  Found on a first build on a laptop with a
newer Ubuntu and Qt 6.10.

- **The GUI did not build from a clone unless Qt was 6.4.2.**
  `gui/tea_qt.moc`, a file Qt's moc generates and which belongs to one
  version of Qt, had been in git since v1.6.53 (v1.6.58 listed it in
  `.gitignore`, which does nothing for a file already tracked).  A clone
  got the 6.4.2 file with a fresh date, `make` took it as up to date,
  and the compiler stopped on its first lines.  The file is out of git,
  is made again when the moc program is newer than it (an upgrade of
  Qt), and CI fails if it or a built program is tracked
  (`make check-tracked`).
- **`make install` builds the GUI** when Qt6 is installed.  It copied
  `tea-qt` only if `make gui` had been run before, and said nothing
  otherwise.  If the GUI does not build, the command-line program is
  installed all the same, with a note; without Qt6 a note names the
  two packages.

On a checkout from before this release: `rm gui/tea_qt.moc` once, or
`make gui-clean`.

The GUI has been built against Qt 6.4.2 only.

## `exit` (v1.6.86)

Found in the desktop GUI: `exit` and `quit` typed in the console did
nothing.  Following it up showed four faults in what `exit` did
anywhere.  No estimate changes.

- **The GUI closes on `exit` or `quit`.**  The request was set in the
  core and no frontend but the terminal one looked at it.  Worse, it
  stayed set: every `do` after it, from the console or the editor, ran
  nothing and said nothing.  The same in the browser, where a note now
  says that the tab is the thing to close.
- **`exit` in a do-file ends that do-file, and the caller goes on**, as
  in Stata: the prompt after `do file`, or the do-file that ran it.  It
  ended the whole session at any depth.  `exit 7` ends the do-file with
  return code 7.  `exit, STATA` leaves tea from inside a do-file (new).
- **`exit` inside a block takes effect where it stands.**  The rest of
  the block ran, a loop went on to its last pass, and the line after
  the block ran too, all before the exit was seen.
- **A brace inside a quoted string is text.**  Braces were counted
  wherever they stood, so `display "{"` opened a block that nothing
  closed, and the rest of the do-file was taken into it and not run,
  without a message.  Braces that balance on one line (a regular
  expression's `{4}`) did no harm, which is why it went unseen.
- `help` listed `while` among the statements; tea has none (the manual
  says so).

Block p1 of `tools/compare/compare.do` (eight pins) puts the do-file
cases and the brace to Stata.  `make gui-test` now also types `quit`
and expects the window to close.

## Comparison block q: estimators not compared before (v1.6.87)

Thirty-odd commands of tea had never been run against Stata.  Block q
of `tools/compare/compare.do` (65 pins) takes the first of them:
`xtabond`, `xtivreg, fe`, `tsfilter hp` and `bk`, `ucm`, `sspace`,
`dfactor`, and `encode`, `decode`, `destring`, `tostring`, `gsort`.
It has not run in Stata yet.  Writing it showed what follows in tea.

### Changed

- **`_b[name]` and `_se[name]` of a name the model does not have are an
  error** (111; 301 when nothing has been estimated), as in Stata.
  They were a missing value, without a word, so a misspelt coefficient
  made everything computed from it missing.
- **`xtabond`: the coefficients are under the names the table shows.**
  They were stored as `Ly` and `Dx` (the dots taken out), and no other
  name worked, `_b[L.y]` included.  The regressors now carry their own
  names (`value`, not `D.value`), as in Stata: the coefficients are
  those of the model in levels.  `e(N)` and `e(N_g)` are stored.
  `noconstant` is accepted.
- **`xtivreg`: `e(N)` and `e(N_g)` are stored.**
- **`ucm`, `sspace`, `dfactor`: `e(N)` is stored.**
- **`tsfilter bk` takes `smaorder()`**, Stata's name for the order of
  the moving average (`k()` still works).

### Known before Stata has spoken

- **`xtabond` has no constant in tea; Stata's default has one.**  With
  `noconstant` the two should agree, and the block pins both forms.
- `xtivreg` reports no constant; Stata's does.  An instrument written
  as `L.x` is refused: generate the lag first.
- `vargranger`, `vecrank`, `irf` and `lpirf` store no results, so
  there is nothing to pin yet.  `tsfilter hamilton` is tea's own.
- The names of the variance parameters differ (`var_level` in tea), so
  the pins read them under each name in turn.
- In tea `sspace` and `arima` give the same log likelihood for the
  same AR(1), to ten digits: a check of one against the other.

### How the block is written

Every estimation is under `capture`, and its return code is a pin, so
a command the other program does not take in that form shows as a
difference in the code and the do-file goes on.  Two of the data sets
are made in the do-file from residues of squares, which both programs
compute exactly: a panel of 100 by 8 for `xtabond` (Grunfeld's ten
firms give 173 instruments, and the sixth digit then depends on the
linear algebra library: tea's own two builds differed there), and
three series with one factor for `dfactor`.

### State of the comparison

`stata19.pins`: 1381 of the 1467 results `compare.do` prints.  Not
there: the four standing differences, and blocks o6 (9), p1 (8) and q
(65), which wait for the next run.

## Fifteenth comparison (v1.6.88)

Run 15, against tea 1.6.87: 1467 results, 1435 agreed.  It was the
first run of blocks o6, p1 and q: 82 pins Stata had not seen.

### Agreed at once

`tsfilter hp` and `bk`; the log likelihoods of `ucm` (local level,
random walk, random walk with drift and a seasonal), `sspace` and
`dfactor`; the coefficients of `xtabond` (one-step and two-step) and of
`xtivreg, fe`, and the latter's standard errors; `encode`, `decode`,
`destring`, `tostring`, `gsort`; `exit` in a do-file, with a code, and
nested; a brace inside a string; `_b[]` of a name that is not there
(111 in Stata too).

### Wrong in tea, corrected

- **`xtabond`, one-step standard errors: too large by the square root
  of 2.**  The variance carried the 2 of var(du) = 2 s2 twice: once in
  the weight matrix, once more by hand.  Every one-step table since
  v1.6.42 had it.  The referee that release was checked against had
  been written from the same formula.
- **`xtabond`, two-step standard errors: about half a percent off.**
  tea used a sandwich at the two-step residuals where the conventional
  estimator is the inverse of X'Z S1^-1 Z'X.
- **`xtivreg, fe` reported no constant.**  It does now, as Stata does:
  -206.3422038 on the comparison's model in both.
- **`summarize`: the sum, the mean and the variance** were off in the
  sixteenth digit (29191.64999999998 for 29191.65).  Stata's are the
  exactly rounded figures, and tea's are now: sums are carried in two
  doubles and the mean is taken out before squaring.  The old formula,
  (sum of squares - square of the sum / n)/(n - 1), also lost digits
  to cancellation for a variable with a large mean and a small spread.
  Checked against exact rational arithmetic on 618 results: 617
  identical, one a unit in the last place off.
- **A result that does not exist was stored as the text `nan`**: the
  standard deviation of one observation, the mean of none.  `display
  r(sd)` then stopped with "variable nan not found".  It is `.` now.
- `ucm` printed `-nan` as the standard error of a variance on the
  boundary.

### Rulings of 2026-12-12

1. No silent failures, as a general rule.  (`_b[]` of an unknown name,
   v1.6.87, stands.)
2. **`xtabond` is refused without `noconstant`.**  Run 15 showed what
   Stata's default does: it reports a constant, and the other
   coefficients are those of `noconstant` to every digit compared.  The
   refusal is the fourth entry of "Stricter than Stata, on purpose".
3. **`while` is implemented.**

### Different, and not changed

- **The local linear trend of `ucm`:** log likelihood 112.141247 in
  tea, 111.220233 in Stata, on the log of the airline series.  The
  model contains the random walk with drift, whose log likelihood in
  tea is 112.141247, so the maximum cannot be lower than that.  Four
  new pins show the variances each program stopped at and the drift
  model on its own.  Until then this is taken to be Stata stopping
  short, as with ARIMA, and not a fault in tea.
- **`exit` inside a loop.**  With the exit in an `if` block in a
  `forvalues` loop, Stata went on to the line after the loop; tea ends
  the do-file.  What Stata's exit ends there (the pass, the loop, or
  the block) one pin could not say; three new ones can.  tea is left
  as it is until they have run.
- The AR coefficient of the `sspace` model, 5e-6 apart with the same
  log likelihood: the optimizer's stopping point, as with ARIMA.  It
  carries a tolerance in the reference file.
- R-squared and the root MSE in the sixteenth digit: the linear
  algebra library's digit.  The two pins are gone.

### State of the comparison

`stata19.pins`: 1455 of the 1476 results `compare.do` prints.

## Sixteenth comparison (v1.6.89)

Run 16, against tea 1.6.88: 1477 results, 1456 agreed.  Every
correction of v1.6.88 was confirmed: the standard errors of `xtabond`,
the constant of `xtivreg` and its standard error, the sums of
`summarize`, `while`.

### Settled by Stata's own figures

- **`exit` inside a loop ends the loop, and the do-file goes on.**
  With the exit in the body of a `forvalues` loop, or in an `if` block
  in the body, Stata does not finish the pass, begins no other, and
  runs the line after the loop.  In an `if` block that is in no loop,
  exit ends the do-file.  tea did the second and, in a loop, ended the
  do-file as well; it now does as Stata does.  Not asked yet, and
  pinned for the next run: which loop takes the exit when one is inside
  another (tea: the innermost), a `while` loop, `exit` with a code in a
  loop (tea: the loop ends with that return code), and a `quietly`
  block in no loop (tea: the do-file ends).
- **The local linear trend of `ucm`: Stata stops short of the
  maximum.**  Its log likelihood for the trend is 111.220233; for the
  random walk with drift, which the trend contains as a special case,
  Stata itself gives 112.141247, the figure tea gives for both.  A
  model cannot fit worse than its own special case.  Stata stopped at a
  level variance of 0.0097; the maximum is at 0.0114 with the other two
  variances at zero.  The two pins stay out of the reference file.

### Rulings of 2026-12-12 (second set)

1. **The ARIMA pins are added** (block d7, 18 pins): the three models
   of block d4 again, with Stata's convergence tolerances tightened.
   If its coefficients then land on tea's, the eleven differences of
   block d4 are shown, by Stata's output, to be where its default rule
   stops.  `arima` in tea reads `tolerance()`, `ltolerance()`,
   `nrtolerance()` and `iterate()`; it has nothing to tighten, and
   refuses an `iterate()` below 100, at which it would not stop.
2. **`xtabond, twostep robust` stays as it is**, with its note: the
   standard errors are the uncorrected sandwich, and Stata's are
   Windmeijer-corrected.

### Still different

The 11 ARIMA results and the AR coefficient of the `sspace` model
(stopping point); which of three collinear regressors is omitted (2);
on purpose: `display` with a format of the wrong kind (2) and `xtabond`
without `noconstant` (1); the local linear trend (2).

### State of the comparison

`stata19.pins`: 1469 of the 1498 results `compare.do` prints.

## Seventeenth comparison (v1.6.90)

Run 17, against tea 1.6.89: 1499 results, 1479 agreed.

### The ARIMA differences are explained

Block d7 reran the three ARIMA models with Stata's convergence
tolerances tightened (`tolerance(1e-12) ltolerance(1e-14)
nrtolerance(1e-13)`).  All 18 results then agree with tea's to the
tolerance of the comparison: the coefficients, their standard errors,
sigma and the log likelihood.

So the eleven differences of block d4, which have stood since the
first run at 1e-5 to 2e-4, are where Stata's default rule stops, on a
likelihood that is flat at its top.  tea, which takes Newton steps to
the end, is at the maximum.  The eleven stay in the list of every run,
because they are what Stata prints by default; the reference file
carries them with a tolerance.

### `exit` with one loop inside another

Stata ends both loops, and the line after the outer one runs.  tea
1.6.89 ended the inner loop only and went on with the outer one; it
now does as Stata does.  The other three cases asked in this run were
as tea had them: a `while` loop, `exit 9` in a loop (the loop ends
with return code 9), and a `quietly` block in no loop (the do-file
ends).  One case is left, pinned for the next run: a loop that runs a
do-file whose own loop has the exit (tea: the inner do-file's loop
ends, the loop that ran it goes on).

### What still differs, and why

Twenty in run 17; nineteen expected from now on.

| pins | what | why |
|---|---|---|
| 11 | ARIMA, block d4 | Stata's default stopping point (block d7) |
| 1 | AR coefficient of the `sspace` model | the same, with the same log likelihood |
| 2 | local linear trend of `ucm` | Stata stops below the likelihood it gives a special case of the model |
| 2 | which of three collinear regressors is omitted | a different, equally valid choice |
| 2 | `display` with a format of the wrong kind | tea refuses, on purpose |
| 1 | `xtabond` without `noconstant` | tea refuses, on purpose |

No difference is left that is unexplained or a fault in tea.

### State of the comparison

`stata19.pins`: 1491 of the 1499 results `compare.do` prints.

## Five data commands (v1.6.91)

Run 18, against tea 1.6.90: 1500 results, 1481 agreed.  The nineteen
that differ are the ones in the table of the v1.6.90 section, each
explained; nothing new.  The last open case of `exit` was confirmed: a
loop that runs a do-file whose own loop has the exit goes on.

New commands, by ruling:

- **`append using FILE [FILE ...]`**, with `generate()`, `keep()` and
  `force`.  Variables are matched by name; a string against a number is
  an error (106) unless `force`.  Every file is read and checked before
  the data in memory change.
- **`input`**: rows of data typed into a do-file or at the prompt, up
  to `end`.  New variables with no data, new variables beside the rows
  there are, or rows below when no variable is named.
- **`levelsof`**, with `local()`, `clean`, `separate()`, `missing`,
  `if` and `in`; `r(levels)` and `r(r)`.
- **`ds`**, with `has(type ...)` and `not(type ...)`; `r(varlist)`.
- **`tempvar`**: the variable is dropped when the do-file that asked
  for the name ends.

Block s1 of `tools/compare/compare.do` (22 pins) puts them to Stata.
It stands last in the file: `input` is the one command whose rows
another program could take for commands.

### Known differences and limits

- `input`: after a faulty `input` line (a variable that exists), tea
  still reads the rows up to `end` and discards them; Stata would take
  them for commands.  No options (`automatic`, `label`) are taken, and
  `input` does not work inside a loop or block.
- `levelsof` writes a number that is not whole as a macro holds it
  (`13.66666666666667`); whether Stata writes it the same way is one of
  the pins.
- `append`: `nolabel` and `nonotes` are read and change nothing.  The
  value labels of a file are defined as `use` would define them.
- In a string, `` \` `` does not keep a macro from being expanded, as
  it does in Stata.  Found while writing the tests; not changed here.

### Not in this release

The four VAR follow-ups (`vargranger`, `vecrank`, `irf`, `lpirf`) store
no results yet.  Stata keeps theirs in matrices (`r(gstats)`,
`e(trace)`) and in an irf file; tea has no matrices.  How tea should
name what it stores is a decision to take first.

### State of the comparison

`stata19.pins`: 1492 of the 1521 results `compare.do` prints.

## `input` as Stata has it; stored matrices (v1.6.92)

Run 19, against tea 1.6.91, stopped in the new block s1 at its second
pin; everything before it was as in run 18 (1481 agreed, the same 19
differ).

### What the stop showed

When `input` names new variables and there are rows in memory, Stata
reads one row of values for each of them and **ends by itself**.  tea
1.6.91 waited for an `end`; in Stata that `end` is then a command, and
there is none of that name.  tea now does as Stata does.  The `input`
line is also checked where it stands, as in Stata: a faulty one is an
error there, and the rows after it are not read as data (1.6.91 read
and discarded them up to `end`).

### Rulings of 2026-12-12 (third set)

1. **A minimal, read-only `matrix`.**
   `matrix NAME = e(b) | e(V) | r(name) | e(name) | OTHER`, a literal
   `(1, 2 \ 3, 4)`, `matrix list`, `matrix dir`, `matrix drop`; in an
   expression `NAME[i,j]`, `rowsof(NAME)`, `colsof(NAME)`.  `e(b)` and
   `e(V)` exist after every estimation.  There are no matrix
   expressions: tea reads what a command stored, under Stata's names.
   A subscript past the size of the matrix is an error (503); whether
   Stata gives an error or a missing value there is one of the pins.
2. **`` \` `` and `\$`** are the character itself; no macro is looked
   up.

### The VAR follow-ups

`vargranger` leaves `r(gstats)`: a row for each line of its table, with
the columns chi2, df and p.  Block t1 (19 pins) compares it and the
matrix commands.  `vecrank`, `irf` and `lpirf` still store nothing;
they are next.

### State of the comparison

`stata19.pins`: 1493 of the 1540 results `compare.do` prints.

## The VAR follow-ups; an old estimate is retired (v1.6.93)

Run 20, against tea 1.6.92: 1520 agreed, 21 differed: the 19 that
stand, and two new ones.  Blocks s1 (`input`, `append`, `levelsof`,
`ds`, `tempvar`) and t1 (`matrix`, `r(gstats)`) are confirmed
otherwise.

### What the run showed

- **`append, generate()`**: the new variable stands after the variables
  in memory and before those the files bring.  tea 1.6.92 put it last.
  Fixed.
- **A matrix subscript out of range** (`b[1,4]` on a 1 by 3): Stata
  gives a missing value and no error; tea gives an error (503).  Not
  decided: until it is, tea keeps the error.

### A fault found on the way: the estimate of an earlier command

After `regress`, then `var` (or any command that leaves `e()` results
of its own and no estimate), tea kept the regression as "the last
estimation": `predict` made its fitted values, `test` tested its
coefficients, `estimates store` stored it, and from 1.6.92
`matrix b = e(b)` copied its coefficients.  No message.  Now such a
command retires the old estimate, and those commands say that there are
no estimates.  For the same reason `vargranger` and `irf create` now
ask that the `var` be the last estimation; they used to run on a VAR
from before a later `regress`.

Two more of the kind, in `lpirf`: a second variable was ignored, and
`lags(1/4)` was read as `lags(1)`.  The first is refused now, the
second is read.

### The VAR follow-ups store their results

- `var`: `e(b)`, `e(V)` (with the covariances between equations),
  `e(Sigma)`.
- `vecrank`: `e(N)`, `e(k_eq)`, `e(n_lags)`, `e(k_ce95)`,
  `e(k_cesbic)`, `e(k_cehqic)`; the vectors `e(trace)`, `e(max)`,
  `e(lambda)`, `e(k_rank)`, `e(ll)`, `e(aic)`, `e(hqic)`, `e(sbic)`.
- `irf create NAME, set(FILE[, replace])` and `irf set FILE`: an irf
  file, a Stata dataset with `irfname`, `step`, `impulse`, `response`,
  `irf`, `oirf`, `cirf`, `coirf`, `fevd`.  No standard errors.
  `use FILE.irf` and `save FILE.irf` read and write it as a dataset.
- `lpirf`: `e(b)`, `e(V)` (the diagonal; the rest missing).

None of this has been compared with Stata yet.  The names are Stata's
as its documentation gives them; how its vectors lie, the order within
`e(b)`, the variables of its irf file and what its `lpirf` estimates
are what block t2 (50 pins) asks.  `lpirf` is the likeliest to differ:
tea's is one variable with Newey-West errors, and its control set may
be one lag longer than Stata's for the same `lags()`.

### State of the comparison

`stata19.pins`: 1532 of the 1590 results `compare.do` prints.

## `lpirf` as Stata estimates it; a fifth stricter-than-Stata entry (v1.6.94)

Run 21, against tea 1.6.93: 1568 agreed, 23 differed: the 20 that
stand, and three of `lpirf`.

### Confirmed

Block t2, 47 of 50: `e(b)`, `e(V)` and `e(Sigma)` of `var`, and the
order of the coefficients within `e(b)`; the vectors of `vecrank`
(`e(trace)`, `e(max)`, `e(lambda)`, `e(ll)`, `e(k_rank)`, as rows) and
`e(k_ce95)`; the irf file: Stata reads it with `use`, and its `irf`,
`oirf`, `cirf`, `coirf` and `fevd` are tea's.

### `lpirf`

Stata's three numbers differed from tea's.  They are reproduced, to
the ten digits Stata's log gives, by this and by none of the other
candidates tried on the same 20 observations:

- the response at step h is the coefficient of `L.y` in the regression
  of y[t+h-1] on the lags of `lags()` and a constant;
- every step is estimated on the same rows, those that have the
  furthest lead;
- the variance divides by T.

tea estimated y[t+h] on y[t] and the lags (one regressor more), each
step on its own rows, with Newey-West errors.  It now estimates what
Stata does.  `e(V)` has the covariances between steps (the regressors
are the same at every step, so they are e_h'e_k / T times (X'X)^-1);
the next run compares one of them, `e(N)`, and the defaults of
`step()` and `lags()`.

- `newey`, tea's own option, keeps the Newey-West errors.
- `lags(#)` with # above 1 is refused: in Stata it is lag # alone, and
  tea read it as the lags 1 to #.  `lags(1/#)` is the form for both.

### Ruling of 2026-12-12 (fourth set)

A matrix subscript out of range stays an error.  It is the fifth entry
of "Stricter than Stata, on purpose".

### State of the comparison

`stata19.pins`: 1582 of the 1595 results `compare.do` prints.

## Five more data commands; three faults (v1.6.95)

Run 22, against tea 1.6.94: 1575 agreed, 21 differed: the 20 that
stand, and one of `lpirf`.

### Confirmed

`lpirf`: the covariance between two steps in `e(V)`, `e(N)`, and 8
steps when `step()` is not given.

### What the run showed

`lpirf` with no `lags()`: Stata's number is reproduced by the lags 1
and 2, and by none of 1, 3, 4 or 5 lags.  tea took the lags 1 to 4.
It takes 1 and 2 now.

### New commands

- `expand [=]exp [if] [in] [, generate(newvar)]`
- `fillin varlist`
- `tsfill [, full]`
- `xtile newvar = exp [if] [in] [weight] [, nquantiles(#) cutpoints(var)]`
  (no `altdef`)
- `split strvar [if] [in] [, generate(stub) parse(strings) limit(#)
  notrim destring ignore("chars") force]`

Written from Stata's documented behavior, not yet compared.  Block u1
(47 pins) asks, among other things: whether `expand` rounds; where the
copies stand; whether `fillin` leaves the data sorted; whether two
blanks in a row give `split` an empty part; and what `limit()` does
with the rest of the string.

### Three faults found on the way

- **Rows added after a sort went past the end of a column's memory.**
  Sorting put each column into new storage of exactly N cells and left
  its recorded capacity at the old, larger figure.  `sort` (or `gsort`,
  `xtset`, `bysort`), then `set obs`, `append`, `input` or anything
  else that adds rows, wrote the new cells outside the allocation
  whenever N was below that capacity: memory corruption, with no
  message, and whatever followed from it.  Old; found when `tsfill`
  did exactly that under the sanitizer build.  Fixed in the sort
  itself.
- **`tsset panelvar timevar`** took the first name for the time
  variable and dropped the second.  It declares a panel now, as in
  Stata and as `xtset` does.
- The `lpirf` default above.

### State of the comparison

`stata19.pins`: 1587 of the 1642 results `compare.do` prints.

## `split` at blanks (v1.6.96)

Run 23, against tea 1.6.95: 1621 agreed, 22 differed: the 20 that
stand, and two of `split`.

### Confirmed

Block u1, 45 of 47: `expand` (it rounds; the copies stand below the
data in the order of the rows; `generate()`), `fillin` (the data are
left sorted; `_fillin`), `tsfill` and `tsfill, full`, `tsset` with two
names, `xtile` (with fweights, `if`, `cutpoints()`), `split` at a comma
(an empty part between two commas), `limit()` (what follows is left
out), two parse strings, `destring`.

### What the run showed

- `split` at blanks: two blanks in a row are one break.  `"d  e"` is
  `d` and `e` in Stata; tea 1.6.95 put an empty part between them.
  Fixed: at blanks `split` takes the words.
- `r(varlist)` of `split` ends in a blank in Stata.  tea's does now.

Two cases of the same kind are tea's reading until the next run says
otherwise: the blank named in `parse(" ")` is treated as the default
is, and `notrim` when splitting at blanks is an error (198).

### State of the comparison

`stata19.pins`: 1634 of the 1646 results `compare.do` prints.

## The estout family for a table of summary statistics (v1.6.97)

Run 24, against tea 1.6.96: 1626 agreed, 21 differed: the 20 that
stand, and one of `split`.

### What the run showed

`split` with `parse(" ")` is not `split` with no `parse()`: two blanks
in a row have an empty part between them (`"d  e"` is `d`, empty, `e`).
tea 1.6.96 had treated the two alike.  Fixed.  Confirmed: `notrim`
when splitting at blanks is an error in Stata too.

### New: `eststo`, `estpost tabstat`, `estadd matrix`, `esttab`

Commands of the `estout` package (not of Stata itself), as far as a
table of summary statistics needs them:

- `estpost tabstat varlist [if] [in], statistics(...) [listwise]`
- `estadd matrix NAME = M [, replace]`
- `eststo [NAME]`, `eststo clear`, `eststo [NAME]: command`
- `esttab [NAMES] [using FILE], cells("a(fmt(2)) b(fmt(0))") [label
  nonumbers mtitles() nomtitles collabels() refcat() title() note()
  addnotes() noobs replace tab csv rtf fixed]`

Also new, because that workflow uses them: a matrix times or divided
by a number (`matrix C = e(count) / 4`); a matrix named through a macro
(after `tempname C`, the matrix the macro names can be assigned,
subscripted and sized); and in `import delimited` the options `delimiter()`,
`varnames(nonames)` and `stringcols(_all)`.

Not there, and each says so: `esttab` without `cells()` (regression
tables: `outreg2`, `estout`), LaTeX and HTML output, `estpost` for
other commands, `estadd scalar` and `estadd local`, `by()` in
`estpost tabstat`.

### How far it is checked

- The summary-statistics do-file of the fertility paper runs from its
  first line to its last and writes its two tables.  Its tab-separated
  table agrees with the workbook kept with the paper's data in 335 of
  338 cells; the other three are the house-price index of the
  low-income group, which has no observations (`NA` in the workbook;
  `.`, `.` and `0` here).  tea writes one row more, `Observations`.
- The comma-separated form writes a cell as `="text"`, as a file the
  package wrote does.
- Not yet compared with the package itself: block v1 (56 pins) asks
  for the vectors `estpost` leaves, `estadd`, the matrix arithmetic,
  and the lines of two tab-separated tables read back as text.  It
  needs `ssc install estout` in Stata; without it the pins are error
  codes and the rest of the file runs.
- The RTF is tea's own markup around the same cells.

### State of the comparison

`stata19.pins`: 1638 of the 1703 results `compare.do` prints.

## The estout family compared with the package (v1.6.98)

Run 25, against tea 1.6.97, with the estout package installed in
Stata: 1680 agreed, 24 differed: the 20 that stand, one of `split`,
and three of the estout family.

### Confirmed

Block v1, 53 of 56: the vectors `estpost tabstat` leaves and `e(N)`,
`e(cmd)`, `e(subcmd)`, `e(stats)`, `e(vars)`; `estadd matrix` (and its
error without `replace`); a matrix times and divided by a number; the
first tab-separated table line by line, with its `Observations` row.

### What the run showed, all four fixed

- A variable with no observation on the rows chosen: `e(count)` is
  missing, not 0.
- A model's title, without `mtitles()`, is its dependent variable:
  empty for posted statistics.  tea wrote the name the results were
  kept under.
- The label of a column whose cells stand below one another is their
  names joined by a slash (`mean/sd`).  tea wrote the first.
- `split, parse(" ") notrim` on `"  d  e "` makes five parts, not six:
  a parse string at the very end has no part after it.

With the first of these the summary-statistics table of the fertility
paper agrees with the workbook kept with its data in all 338 cells
(the workbook's `NA` being the package's `.`).

### Ruling of 2026-12-13

`esttab` without `cells()`, the table of regression coefficients, is
not built: those tables are left to `outreg2` (and `estout`).  The
message says so.

### State of the comparison

`stata19.pins`: 1695 of the 1704 results `compare.do` prints.

## PNG graphs through a converter (v1.6.99)

Run 26, against tea 1.6.98: 1685 agreed, 20 differed: the 20 that
stand, and nothing else.  Blocks u1 (`expand`, `fillin`, `tsfill`,
`xtile`, `split`) and v1 (the estout family) are confirmed whole.

### Ruling of 2026-12-13 (second)

`graph export NAME.png` makes a PNG.  tea still draws SVG and nothing
else; the PNG is made from the SVG by a program outside tea:

- `rsvg-convert` if it is installed, otherwise `inkscape`;
- with neither, an error (198) that names them and how to install one;
  no file is written;
- in the browser edition, which can run no program, a warning; no file
  is written and the do-file goes on.

`width(#)` and `height(#)` give the size in pixels, `as(png)` asks for
a PNG whatever the extension.  Other formats (`.pdf`, `.eps`) remain an
error.  No file is ever written under a name other than the one asked
for.

Stata writes PNG itself; the picture is not Stata's picture in either
case, so there is nothing here for the comparison file.  `make
more-test` checks that the file is a PNG of the width asked for when a
converter is installed, and the error when none is in reach.

### State of the comparison

`stata19.pins`: 1696 of the 1704 results `compare.do` prints.  The
eight others are the differences that stand.

### A fault found on the way: a line that was not drawn

`lcolor(forest_green)`, and any other color name of Stata's that SVG
does not have, went into the SVG as it stood, where it is no color:
the series was not drawn and nothing said so.  The residual chart of
the fertility paper showed two of its three series.  Stata's names of
that kind are colors now, `gs0` to `gs16` are grays, and any other
name tea does not know is a warning, drawn in the first color of the
palette.

Seen on the same chart and not fixed here: `subtitle()` is not drawn,
`legend(order(1 "text" ...))` keeps the variable names, `connected`
draws no markers, `xline()` and `yline()` with suboptions draw no
line, `ylabel(, format())` is not applied.  None of them says so.

A second one: `saving(g.svg, replace)`, Stata's usual form, wrote a
file named `g.svg, replace`.  The name is what stands before the comma
now, in `twoway`, `graph box`, `graph combine`, `scatter`, `histogram`
and the other plots.

## twoway draws its options; PNG falls back to SVG (v1.6.100)

No Stata run since 1.6.99.  Two rulings of 2026-12-13 (third set).

### `graph export NAME.png` when no PNG can be made

With neither `rsvg-convert` nor `inkscape` installed, and in the
browser edition, the graph is written as `NAME.svg` and a warning says
so; the do-file goes on.  (1.6.99 gave an error on the desktop and
wrote nothing in the browser.  This also replaces the ruling behind
1.6.81, under which nothing was ever written under another name.)

### The options of `twoway`

`twoway` passed over every option it did not know, without a word.
On the residual chart of the fertility paper that was the subtitle,
the texts of the legend, the markers, the vertical line and the format
of the y labels.  Now drawn:

- `subtitle()`;
- `legend(order(1 "text" ...))`, `legend(label(# "text"))`,
  `legend(position(#))`; the text of a key is the variable's label, as
  in Stata, where tea wrote the name;
- the markers of `connected`, and `msymbol()` for every series: circle,
  diamond, triangle, square, X, plus, point, small and hollow forms;
  `msize()`;
- `xline()`; several values in one `xline()` or `yline()`; `lwidth()`
  for them and for series;
- `ylabel()` and `xlabel()` with a list of values, `#n`, `format()` and
  `nogrid`; `xscale(range())`.

An option that changes what Stata draws and that tea still does not
draw is named in a warning (`not drawn by tea: text, yscale(log) ...`).
Options that only tune the look (regions, schemes, sizes, angles) are
passed over as before.

The picture remains tea's own: it is not Stata's picture, the legend is
inside the plot wherever `position()` and `ring()` put Stata's, and the
colors are those of the names, not a scheme's.  There is nothing here
for the comparison file.  `scatter`, `line`, `histogram` and the other
single plots are a different piece of code and have not been gone
through in the same way.

## scatter, line and histogram on the twoway code (v1.6.101)

No Stata run since 1.6.98.  Ruling of 2026-12-13: the single-plot
commands are gone through the same way as `twoway`.

### What they did

`scatter`, `line` and `histogram` were drawn by a smaller piece of code
of their own.  It read `title()`, `xtitle()`, `ytitle()`, `saving()`
and, for the histogram, `bins()` and `freq`.  Every other option was
passed over without a word: `mcolor()`, `msymbol()`, `lcolor()`,
`lpattern()`, `subtitle()`, `xline()`, `legend()`, `ylabel()`, `by()`,
and `name()`, so that the graph was not there for `graph combine`.
For the histogram also `normal`, `frequency`, `percent`, `bin()`,
`width()`, `start()` and `color()`: the Stata spellings.  `histogram x,
bin(10) frequency` drew a density with tea's own number of bins.

Three more faults of the same kind:

- `twoway scatter y x || line y x` drew the first plot and dropped the
  second;
- `twoway (line y1 y2 x)` drew y1 against y2 and dropped x;
- `scatter y x, title("T")` wrote the title with its quotation marks.

### What they do now

`scatter` and `line` are `twoway` graphs of one plot, drawn by the same
code, with all its options and its warning for what is not drawn.

- Several y variables: `scatter y1 y2 x`, `line y1 y2 x`, and the same
  inside `twoway ( )`.  A style option lists one value for each:
  `lcolor(navy maroon)`.
- Plots joined by `||`, each with its own `if`, `in` and options.
- `lfit` and `qfit`, the fitted line and parabola.
- `tsline`, and `ttitle()`, `tlabel()`, `tline()`, `tscale()`.
- `graph twoway ...`, and `in` on `twoway`.
- Weights.  `scatter y x [aweight=w]` sizes the markers, the area in
  proportion to the weight; `lfit` and `qfit` are the weighted fits
  (checked against `regress [aweight=w]`).  A weight after the last
  plot of `twoway` is for every plot.  `line`, `tsline` and `lowess`
  refuse a weight (101), a negative weight is an error (402), and
  `iweight` is refused.  Until now `scatter` refused every weight and
  `twoway (scatter y x [aw=w])` took the weight out of the plot and
  drew as if it were not there.
- Time-series operators in a plot's variables.
- An option of the graph written inside a plot, `(line y x, xline(5))`,
  applies to the graph.  It was dropped without a word.

`histogram` has Stata's options: `bin()`, `width()`, `start()`,
`discrete`, `density`, `fraction`, `frequency`, `percent`, `normal`,
`color()`, `fcolor()`, `lcolor()`, and the options of a twoway graph.
It prints the bins it used and leaves `r(N)`, `r(bin)`, `r(width)`,
`r(start)`, `r(min)`, `r(max)`, `r(area)`.  `kdensity`, `addlabels`,
`horizontal`, `gap()` and `by()` are named in the warning; weights are
refused, as before.

### What changed for scripts that ran

- A line joins its points in the order of the data, as in Stata,
  unless `sort` is given.  `twoway (line ...)` and `connected` sorted
  by x every time; `line` alone already followed the data.  On data not
  sorted by x the picture changes.
- The number of bins of a histogram without `bin()` is Stata's
  `min(sqrt(N), 10*log10(N))`, rounded down; it was
  `min(ceil(sqrt(N)), 50)`.  For 200 rows: 14, where tea drew 15.
- `twoway` gives an axis the variable's label as its title when none is
  asked for, as in Stata; it drew none.  `scatter` and `line` wrote the
  variable's name, and now its label.
- An x variable with a date format is written as dates on the axis.
- The warning names more: `caption()`, `aspectratio()`, a second axis
  (`yaxis(2)`), `recast()`, `jitter()`, `cmissing()`, the colors of a
  marker's fill and outline, tick options.  Only the look of the frame
  (`graphregion()`, `plotregion()`, `scheme()`, `xsize()`, `ysize()`,
  `scale()`, margins) is passed over.

### The audit of qualifiers

`tools/audit_qualifiers.py` compared what a command printed with and
without a qualifier.  A graph command prints one line whatever it
draws, so the audit now compares the graph too; otherwise a weight
that changes only the picture counts as ignored.  Four graph forms
were added to its list (310 checks).

### Block w1 of the comparison

50 pins, none confirmed yet: what `histogram` leaves in `r()` for the
default bins at 20, 45, 74, 150 and 200 rows, for `bin()`, `width()`,
`start()`, `discrete` and the four scales, the return codes of what it
refuses, the return codes of the single-plot forms above, and those of
weights on a scatter, a fit, a line, a lowess and a histogram.  Every
graph there is made with `nodraw` and under `capture`.

Guesses that the run will settle: `r(area)` for `percent` (tea:
100 times the width) and for `discrete`; whether `r(bin)` is set with
`discrete`; the return codes of `bin()` with `width()`, of a `start()`
above the smallest value, of two scales at once, of `tsline` before
`tsset`, of a weight on a `line` and a `lowess` (tea: 101), and of a
negative weight (tea: 402).  Stata's `histogram` takes `fweight`; tea
refuses it, and that pin will differ.

Still not there: `kdensity`, `graph bar`, `twoway bar` and `area`,
`by()`.  The legend is inside the plot.

## kdensity, bars, areas, by() and bar charts (v1.6.102)

The twenty-seventh Stata run was of 1.6.100 again (1.6.101 was not
merged yet): 1685 pins agree and the 20 differences are the standing
ones.  Blocks w1, x1 and x2 have still not been run in Stata.

Rulings of 2026-12-13 (fourth set): `histogram` takes `fweight`; build
`kdensity`, `graph bar`, `twoway bar` and `area`, and `by()`; document
the scale of weighted markers.

### Built

- `kdensity`, with Stata's eight kernels under its names, its default
  width `0.9 m / n^(1/5)`, `n()`, `at()`, `generate()`, `normal`,
  `nograph`, `fweight` and `aweight`, and `r(bwidth)`, `r(n)`,
  `r(scale)`, `r(kernel)`.  The kernels are checked against their
  formulas in test 110, at a point, to six places.
- `twoway`: the plots `bar` and `area` (`base()`, `barwidth()`), and of
  one variable `histogram` and `kdensity`.
- `histogram`: `[fweight=]`; `kdensity`, `addlabels`, `gap()`.
- `by()` on `twoway`, `scatter`, `line`, `tsline` and `histogram`: a
  panel for each group, on the axes of all unless `rescale`; `total`,
  `rows()`, `cols()`, `title()`, `subtitle()`, `note()`, `legend(off)`.
  A histogram's bins are those of the whole sample in every panel.
- `graph bar` and `graph hbar`: statistics `mean median p1..p99 sd sum
  count min max iqr`, or the percent or count of the observations with
  no variable; up to two `over()`, three with `asyvars`; `stack`,
  `percentages`, `blabel(bar)`, `bar(#, color())`.  The values over the
  bars are checked against `summarize` in test 110.
- `graph box` names the options it does not draw.  `ytitle()` and
  `by()` on it were passed over without a word.

### tea's own, where Stata's picture cannot be matched or is not known

- The size of a weighted marker: the area is in proportion to the
  weight and the largest weight of the graph has a radius of 14
  points.  Stata scales otherwise.  Which marker is larger is the same;
  how large is not.
- A by-graph: the legend is drawn once, inside the first panel; the
  titles of the axes are repeated in every panel; a panel's title is
  the value of its group.
- A bar chart: the legend is under the plot; with `(percent)` and two
  `over()` the percents are of all the rows, summing to 100 over all
  the bars.
- `kdensity`: the points run from the smallest value less the width to
  the largest plus it.  That is a guess; pins x1.points.* will say.

### Two faults found beside the graph work

- A negative number in an `in` range is counted from the end, as in
  Stata: `in -5/l` is the last five rows.  It was no bound at all, and
  `summarize x in -5/l` was a summary of every row, without a word.
  `F` and `L` are taken like `f` and `l`.
- `sysuse NAME, clear` and `import ..., clear` drop the value labels of
  the data they replace, as `use ..., clear` did.  They stayed: a
  `label define` of the same name then failed (110), and a new variable
  could be given a label that belonged to the old data.

### Not decided: `in` beyond the data

`summarize x in 250/260` on 200 rows selects no row and returns 0, for
every command.  So do `in 0/5` (read as 1/5) and `in 10/5` (no row).
Block x2 pins what Stata returns for each.  The suggestion is to follow
it: an error, 198 if the pins say so, from the one place that reads
the range.  Nothing is changed until that is ruled.

### Still not there

`graph pie`, `graph dot`, a second axis, `twoway` plots other than
those listed (`spike`, `rarea`, `rcap`, `dropline`, ...), `histogram,
horizontal`, weights and `by()` on `graph bar` and `graph box`,
`by()` on `kdensity`.  Each is an error or a name in the warning.

### Blocks w1, x1, x2 of the comparison

113 pins, none confirmed: w1 (69) the histogram's `r()` and the return
codes of the graph commands, now with `fweight`, `by()`, bars and bar
charts; x1 (32) `kdensity`; x2 (12) `in` and labels.

## Run 28: in beyond the data, return codes, weights, kdensity (v1.6.103)

Run 28, of 1.6.102: 1750 pins agreed and 68 differed, the 20 that stand
and 48 in the blocks added by 1.6.101 and 1.6.102.

### Confirmed

65 new pins as they stood: the eight kernels of `kdensity` at given
points, with and without weights; its default width and number of
points; its points, from the smallest value less the width to the
largest plus it (a guess in 1.6.102, now known); a negative number in
an `in` range; the value labels after `import delimited, clear`; and
the return codes of `by()`, of the plots of `twoway`, of `graph bar`
and `graph hbar`, and of what `histogram` and `kdensity` refuse.

### in beyond the data is an error

`in 250/260` on 200 rows, `in 190/260`, `in 201`, `in 0/5` and
`in 10/5` are code 198 in Stata, for `summarize`, `count`, `list`,
`generate` and `regress` alike.  tea selected no row, or read another
range (`in 0/5` as `in 1/5`), and went on with return code 0.  It is
now the same error, `observation numbers out of range`, raised in the
one place that reads the range, for every command that takes `in`.
A do-file that relied on an empty selection now stops.

### histogram leaves nothing in r(), in Stata

All 26 pins that read `r(N)`, `r(bin)`, `r(width)`, `r(area)` after
`histogram` were missing in Stata, with return code 0.  So the bins of
1.6.101 are still not compared.  Two changes:

- Those pins are now the return code alone.  They agree.
- `twoway__histogram_gen` is new in tea: Stata's command for the bins
  as numbers, with the same seven results in `r()` and, with `gen()`,
  the heights and centers of the bins.  Block w2 (37 pins) compares the
  two programs through it: the default number of bins at 20, 45, 74,
  150 and 200 rows, `bin()`, `width()`, `start()`, `discrete`, the four
  scales, `fweight`, the heights.  Not yet run in Stata.

tea's `histogram` still leaves its seven results in `r()`.  That is
more than Stata, not less.  One pin, `w2.probe.draw`, asks whether
Stata does the same when the graph is drawn (the pins of run 28 all
had `nodraw`).

### Return codes, from Stata

- too few variables for a plot, `scatter y`: 102 (tea had 198);
- too many, `histogram x y`, `kdensity x y`, `(histogram x y)`: 103
  (198);
- a string variable in a plot or a histogram: 109 (111);
- `histogram D.x`: 101, no time-series operator (tea drew it);
- `kdensity` with no observation: 0 (2000).  tea says in a line that
  nothing is drawn;
- `kdensity, n(500) generate(a b)` on 200 rows: 0 (198).  tea keeps 200
  points and says so; what Stata keeps is pinned for the next run.

### Weights, from Stata

- A weight after the plots of `twoway` is an error, 198.  1.6.101 and
  1.6.102 gave it to every plot.
- `line y x [aweight=w]` is taken, 0.  tea refused it (101).  The line
  is drawn as without the weight: there is no marker for it to size.
  The audit of qualifiers lists this case as one where Stata itself
  does nothing with the qualifier.
- `scatter y x [aweight=w]` with negative weights is drawn, 0.  tea
  gave 402.  It now leaves those points out and names them in the
  warning; what Stata draws for them is not known.
- Still tea's, not pinned until the next run: `tsline`, `bar` and
  `area` refuse a weight, `connected` sizes its markers, a fit with a
  negative weight is 402.

### kdensity's r(scale)

Stata's is 3.776 where tea had 0.083, on five points.  It is one over
the sum of the densities at the points: that reproduces Stata's number
to the last digit printed on both data sets of block x1 (3.77615044
and 31.3603878529).  tea had 1/(N h).

### The comparison now

1857 pins; 1800 confirmed.  Not confirmed: block w2 (37) and 12 more of
w1 and x1 added here, and the 8 that stand.

## A weighted line says so; no exceptions in the audit (v1.6.104)

No Stata run since 1.6.103.  Rulings of 2026-12-13 (fifth set): `in`
beyond the data stays an error; `twoway__histogram_gen` stays;
`kdensity` with more points than rows keeps as many as there are rows;
every graph of the comparison is made with `nodraw`.

### A weight on a line

Stata takes `line y x [aweight=w]` and draws the line it draws without
the weight.  1.6.103 did the same and said nothing, and the audit of
qualifiers carried a list of such cases, with this one entry, to let
it pass.  Now tea says what it did, once for a command, on the error
stream:

    note: line: a weight has no effect on a line; it is drawn as without the weight

The return code is 0, as in Stata, and the picture is the same.  The
audit has no list of exceptions any more.  It reads the error stream
as well as what the run printed, so a qualifier must change the
result, be refused, or be answered in words.  Two runs of the same
command give the same output with the error stream included (checked
on the 68 commands of its lists), so a qualifier that is passed over
still fails it.

### The comparison

The pin that drew a histogram to see whether Stata then fills `r()` is
gone: the run stays without a graph window.  What is known is from run
28, with `nodraw`: Stata's `histogram` leaves nothing in `r()`.  tea's
leaves its seven results, which is more than Stata and breaks no Stata
do-file; the bins are compared through `twoway__histogram_gen`.

1856 pins; 1800 confirmed; 48 added by 1.6.103 not yet run (block w2,
36, and 12 of w1 and x1); 8 that stand.

## A research project, Windmeijer, joinby, pctile, legends (v1.6.105)

No Stata run since 1.6.103.  Rulings of 2026-12-15: `histogram` keeps
its `r()` results, noted under "More than Stata"; `generate` and
`replace` print what Stata prints; the legend goes outside the plot,
then range plots, then a second y axis, and `graph pie` and `graph dot`
are not built; Windmeijer's correction first, then `pctile` and
`joinby`.

### A project of Mico's, run as it stands

A multivariate filter of GDP for the United States: three do-files and
eleven they call, a workbook, and the data file and charts Stata made
of them.  tea 1.6.104 stopped at the fifth line.

Data preparation now runs to its end, and each of the 82 variables it
makes agrees with the Stata file to 1e-5 (Stata keeps them as floats).
The charts that need no model results are drawn.  The models are not
run: they are written in the error form of `sspace`, with `e.` terms,
which tea's `sspace` does not take yet.  That is the next piece.

What it took, each a difference from Stata that is now gone:

- `import excel`: a cell holding an error of the workbook (`#N/A`) is a
  missing value.  It was a string, and made its whole column one.
- `predict, r`: any short form of `residuals`.
- `arima y, ar(1/2)`: the lags as a list.  A list with a gap is
  refused, since tea has no such model.
- `predict` after `arima`: `xb`, `y`, `residuals`, `yresiduals`.  It
  was refused.  `tsappend, add(#)` is new, and the rows it adds hold
  the forecasts.
- `#delimit ;` in a block.  It was read only outside one.
- `mat` for `matrix`.
- Time-series commands leave out rows without data at the end of the
  sample.  They called them a gap.
- `do FILE arguments` and `args`.  The arguments were not read.
- A do-file has locals of its own.  It shared those of its caller, so
  a local set in one was seen in the other.  A do-file that relied on
  that is no Stata do-file, but it ran in tea, and now does not.
- `describe, short`.
- `graph save`, `graph combine` of `.gph` names, `graph export` of
  formats other than SVG and PNG: see below.
- The short names of graph options (`lw`, `lp`, `lc`, `ysc`, `xli`,
  `leg` ...) and the line patterns `longdash_dot` and `shortdash_dot`.
  The short names were named in the warning and not drawn; the two
  patterns were drawn solid without a word.

One fault of tea's own, found on the way: `arima` on a sample with a
missing value in it joined the rows on either side and fitted that.
Stata fits the model with the gap in it.  tea now refuses (198) until
it can do the same.

And two that are not Stata's way but are said aloud: `export excel
FILE.xls` writes the `.xlsx` format under that name, with a warning (it
wrote it without one); `graph export FILE.emf` writes `FILE.svg`, with
a warning (it was an error).

### generate and replace say what Stata says

    generate y = x if x > 2       (2 missing values generated)
    replace x = 10 if x == 1      (1 real change made)
    replace y = . if x == 3       (1 real change made, 1 to missing)

`generate` prints nothing when no value is missing.  `replace` counts
the values that are no longer what they were; a value replaced by
itself is not a change.  Both printed `(n values changed)`.  92 of the
tests' expected outputs changed with it, in these lines only and in
the one below.

`list` and `tabulate` write a number that is no integer with `%9.0g`,
in full: 1970.75 was shown as 1971.

### xtabond, twostep robust: Windmeijer's correction

`twostep robust` printed the sandwich at the second-step residuals,
with a note that Stata's standard errors were not those.  It now
prints Windmeijer's (2005) corrected ones, and takes `vce(robust)`.
On the data of block q1: .0828319 and .0609174, where the conventional
two-step ones are .0560049 and .0470143.  An independent computation
(`tools/referee_xtabond_windmeijer.py`: numpy, the derivative of the
second step by finite differences where tea has it in closed form)
gives the same to nine digits.  Stata has not been asked yet: block y1.

### joinby, pctile, _pctile

New.  `joinby` forms every pair of rows that agree on the key;
`unmatched()` and `_merge()` as in Stata; `update` and `replace` are
not there.  `pctile` and `_pctile` use the rule of `summarize, detail`
and take weights; `altdef` is not there.

### Graphs

- The legend is outside the plot, under it, and the plot is shorter
  for it.  `legend(position(#))` places it by the clock, `ring(0)`
  inside the plot, `cols()` and `rows()` shape it.  It was always
  inside, at the top left, on top of the data.  With `by()` there is
  one legend under the panels.
- `rarea`, `rline`, `rcap`, `rspike`, `rbar`: a range between two
  variables.
- `yaxis(2)`: a second y axis at the right, with `ytitle()`,
  `ylabel()` and `yscale()` taking `axis(2)`.
- `graph save FILE`: tea has no `.gph` format.  The graph is kept
  under the name of the file, `FILE.svg` is written, and a note says
  so; `graph combine a.gph b.gph` finds the graphs kept that way.
- An unknown line pattern is named in the warning.

Every picture differs from that of 1.6.104 where there is a legend.

### The comparison

Block y1, 81 pins: do-file arguments and locals, `#delimit` in a
block, `describe, short`, `tsappend`, `predict` after `arima`,
`joinby`, `pctile`, `_pctile`, `xtabond` with robust standard errors
in one and two steps, and the return codes of the new graph options.

1937 pins; 1800 confirmed; 129 not yet run in Stata (48 of 1.6.103, 81
of this release); 8 that stand.

`tools/compare/probe_graphbar.do` is for Stata alone.  It asks what
`graph bar (percent), over(a) over(b)` takes its percentages of: all
rows, the outer group or the inner one.  tea takes them of all rows.

## Run 29; sspace in the error form (v1.6.106)

Run 29 was of 1.6.105: 1876 pins agreed, 62 differed, the 20 that stand
and 42 new.  The project of 1.6.105 was run in Stata 19.5 as well, by
`usa_pins.do`.  Rulings of 2026-12-15 (second set): the legend stays
under the plot; a do-file keeps locals of its own; `graph save` as it
is; next, `sspace` in the error form.

### Confirmed by run 29

Block x1 (`kdensity`) whole, and 73 of the 81 pins of block y1:
do-file arguments and locals, `#delimit` in a block, `describe,
short`, `tsappend`, `joinby`, `pctile`, `_pctile`, the range plots,
`yaxis(2)`, the short names of graph options, `graph save` -- and
`xtabond` with robust standard errors in one and two steps.
Windmeijer's correction agrees with Stata's to seven digits.

### Changed to what Stata does

- A weight on `bar`, `area`, `tsline` and the range plots is taken (0)
  and changes nothing; tea says so in a note.  It refused them (101).
- A negative weight in `lfit` or `qfit`: the rows are left out, with a
  warning (0 in Stata).  It was 402.
- `kdensity D.x`, and the `histogram` and `kdensity` plots of `twoway`
  with an operator, are refused (101), as `histogram D.x` already was.
  tea drew them.
- `twoway__histogram_gen, gen()` writes no row for an empty bin.

### twoway__histogram_gen, again

Stata's command left nothing in `r()` in any of the 28 calls, and
returned 0 for a start above the minimum and for no observations,
where tea stops (198, 2000).  The block now compares through `gen()`:
the number of rows, the first and the last center, the first height
and the sum of the heights of seventeen cases (pins `w2g.*`).  The
first bin holds the minimum and the last the maximum, so widths and
numbers of bins follow from those.  tea's `r()` results stay, more
than Stata, like those of `histogram`.  Two lines marked `PROBE` ask
whether `display` or `return` fills `r()` in Stata.

Seven pins on `arima` and `predict` were on a series that Stata's
`arima` could not fit (1400, a sine with a trend).  They are asked
again on the Nile.

### sspace in the error form

    sspace (s1 L.s1 L.s2 e.s1, state noconstant) (s2 L.s1, state noconstant)
           (y s1 L.y s2 x1 x2 e.y, noconstant) if t >= 1995, constraints(1/7)

New: coefficients on the errors (`e.NAME`), regressors and lags of the
dependent variable in the observation equations, `if` and `in`, exact
diffuse start for a model whose states are all nonstationary.  With it:

- `constraint`: a term may be a parameter times or divided by a number,
  a scalar or an expression in parentheses, evaluated when the model is
  fitted: `[y]e.y = [s1]e.s1*40*k*(1-rho)`, `[y]L.y = rho`.
- `predict NAME, states smethod(smooth) [equation(STATE) rmse(NAME)]`.
- `estat ic`, after any estimator that leaves `e(ll)` and `e(rank)`;
  the matrix `r(S)` as in Stata.  `arima` and `sspace` now leave
  `e(rank)`.

Checked on the project: thirty models, each fitted nine times inside a
bisection on a variance ratio.

- On Stata's own data file: the thirty ratios the bisection ends on
  are Stata's, digit for digit; the log likelihoods agree to 3e-9 (12
  digits); the coefficients to 4e-6 at worst; the smoothed trends to
  3e-7 and their standard errors to 2e-6.  Where they differ, tea's
  likelihood is the higher or the same within 3e-9: Stata stops a
  little before the maximum, as with `arima`.
- On the data as tea prepares them (doubles, where Stata keeps
  floats): the same thirty ratios; log likelihoods within 9e-4,
  coefficients within 4e-4, trends within 5e-6.

Not Stata's, and said: the sign of an error's coefficient is not
identified.  Stata reports a negative one in 4 of the 30 models; tea
reports the first free one positive.  The comparison takes absolute
values.

Not built, each refused in words: `covstate()` and `covobs()` other
than `identity`; a variable or a constant in a state equation; a model
with roots on the unit circle and roots inside it together (it needs a
partly diffuse start); `predict` with `smethod(onestep)` or
`smethod(filter)`, with `xb`, `y`, residuals, or with `if` and `in`.

### Three faults found on the way

- **The smoothed variance in the diffuse periods.**  The exact diffuse
  smoother kept one of the three matrices it needs for the variance of
  a smoothed state, so in the first periods (two, for a trend with two
  unit roots) the variance was too small: the first was 0.  The states
  themselves were right.  Nothing printed it until `rmse()`; `ucm` and
  `dfactor` do not report it.  Now the standard error of a Hodrick-
  Prescott trend is the same at its two ends, and sums to Stata's.
- **e() after a do-file.**  When a do-file that held an estimation
  command returned, the results that command had left beside the
  estimates -- `e(ll)`, `e(N)`, `e(rank)` of `arima` and `sspace` --
  were dropped.
- **A statement over several lines under `#delimit ;`** kept its tabs
  and line ends, and an option that began a line after a tab was not
  seen: `sspace ..., <newline><tab>constraints(1/7)` was fitted without
  its constraints and then refused for an option it did not know.

`fileread()` and `fileexists()` are new, for the probe below and for
anyone else.

### The probe for graph bar

The first probe read Stata's SVG with `import delimited` and found no
rectangle in it.  The new one reads the file whole with `fileread()`
and prints the pieces that draw a rectangle, a path or a text.  The
question stands: what `graph bar (percent), over(a) over(b)` takes its
percentages of.

### pins.py

A pin with several values is compared value by value, with the
tolerance (it was compared as text).  `--plain` is for two logs that
are not logs of `compare.do`.

### The comparison

Block y2, 63 pins: the error form on the Nile (a local level, the
Hodrick-Prescott filter at two ratios, a regressor, a lag, a stationary
state with a constant), `predict` with `rmse()`, `estat ic`.

1999 pins; 1889 confirmed in twenty-nine runs; 102 not yet run in
Stata; 8 that stand.

## Run 30; roots of both kinds; onestep and filter (v1.6.107)

Run 30 was of 1.6.106: 1973 pins agreed, 27 differed, the 20 that
stand and 7 others.  Rulings of 2026-12-15 (third set): the first free
coefficient of an error is reported positive; `kdensity D.x` stays
refused; next, a model with roots on and inside the unit circle, then
`predict` with `smethod(onestep)` and `smethod(filter)`.

### Confirmed by run 30

`sspace` in the error form, 59 of the 63 pins of block y2: every log
likelihood, the order of `e(b)`, the Hodrick-Prescott filter by a
constraint held in a scalar, `predict` with `rmse()`, `estat ic` and
`r(S)`.  The other four are estimates that differ from Stata's in the
seventh digit, Stata stopping a little before the maximum; they are in
`stata19.pins` at Stata's value with a tolerance.  Also confirmed: the
bins of a histogram through `gen()`, 15 of 17; `arima` and `predict` on
the Nile.

### graph bar (percent) with two over() groups

Answered.  Stata's percentages are of all observations, not of the
outer group or the inner one: in the exported graph the four bars are
as 58 : 17 : 14.5 : 10.5, the shares of the four cells in the 200
rows, and the axis puts the first at 58.  tea drew that already.

### twoway__histogram_gen, settled

Stata's command does its work when it has something to make: `gen()`
or `display`.  Called with neither it returns 0 and leaves `r()` as it
was, which is what runs 28 and 29 saw.  With `display` it fills `r()`
(`PROBE w2.display.rbin`: 14 bins, 200 rows, tea's numbers).  With
`gen()` and a start above the minimum it stops with 198, as tea does.
With `gen()` and no observations it returns 0 and makes the two
variables, empty; tea stopped with 2000 and now does the same.

A trap in the pin: Stata takes `w2h` for `w2half`, a variable of the
block, where `w2h` itself did not exist, and printed that variable's
numbers.  The variable has another name now.

### Not built, and now known to be in Stata

- `arima y, ar(1 3)`: a list of lags with a gap.  Stata fits it; tea
  refuses (198).
- A constant in a state equation of `sspace`: Stata takes it (the
  local level with a drift has log likelihood -633.07357 on the Nile);
  tea asks for `noconstant`.

These two and `predict` after `sspace` with `xb`, `y` or residuals are
refusals of something Stata runs.  They are not in "Stricter than
Stata, on purpose": they are not built.

### Roots on the unit circle and inside it together

    sspace (lev L.lev e.lev, state noconstant) (u L.u e.u, state noconstant)
           (y lev u, noconstant), constraints(1/3)

A trend and a stationary component in one model.  The space of the
states is split into the part the stable roots of the transition
matrix act on and the rest; the first starts at its stationary
distribution, the second diffuse.  Checks:

- A level that moves by a stationary AR(1) is `arima(1,1,0)` on the
  series: the log likelihood of the levels is that of the differences
  less ln(2 pi)/2 for the one diffuse observation.  The two agree to
  eight decimals, the coefficients too.
- The stationary state's standard error in the first period is its
  stationary one, sigma/sqrt(1 - phi^2).

Stata has not been asked: block y3.  One of its pins is a model whose
stable part does not lie along the axes of the states, where a
different convention for the diffuse part would show as a constant in
the log likelihood.

### predict, states: onestep, filter, if and in

`smethod(onestep)`, the default as in Stata, and `smethod(filter)` are
there, and `if` and `in`.  While a state is diffuse its `rmse()` is
missing; its value is what the filter holds (0 before the first
observation of a local level).  What Stata puts in those rows is asked
in block y3.

### A fault found on the way: format with several variables

`format x y %9.2f` gave `x` the "format" `y` and left `y` alone,
without a word: the command read two words, a variable and a format.
It takes a list of variables now, with the format last or first, as in
Stata, and says so when there is no format or there are two.

### The comparison

Block y3, 34 pins.  2033 pins; 1989 confirmed in thirty runs; 35 not
yet run in Stata (block y3 and `w2g.startabove`); 9 that differ and
stay: the 8 that stand, and `arima` with a gapped list of lags, which
is not built.

## Run 31; a constant in a state equation; arima with a gap (v1.6.108)

Run 31 was of 1.6.107: 1999 pins agreed, 35 differed.  Rulings of
2026-12-15 (fourth set): build the constant in a state equation; build
`arima` with a gapped list of lags; a constraint that multiplies two
parameters stays refused.

### Confirmed by run 31

`sspace` with roots on the unit circle and inside it together: every
log likelihood of block y3, also that of the model whose stable part
does not lie along the axes of the states, so the convention for the
diffuse part is Stata's.  `predict` with `onestep`, `filter` and `if`.
Eight pins are estimates, or states computed from them, in the seventh
digit; they are in `stata19.pins` at Stata's value with a tolerance.

### Changed to what Stata does: the diffuse periods of predict

In the periods in which a state is still diffuse as the period begins
(the first, for a local level), Stata leaves the state and its `rmse()`
missing under `smethod(onestep)` and under `smethod(filter)`.  tea
1.6.107 gave the filter's numbers there (0 and 1120 for the Nile).  It
leaves them missing now, for every state of the model; whether Stata
does that for a stationary state beside a diffuse one is asked in block
y4.

### A constant in a state equation

A state equation has a constant unless `noconstant`, as in Stata;
1.6.106 and 1.6.107 asked for the option.  A level with a drift on the
Nile has log likelihood -633.073571; Stata's, from run 30, is
-633.07357.  In a stationary state the constant gives the mean, and
the model is the one with the constant in the observation equation
(same likelihood).  `predict` adds what the constants contribute to
the states.

### arima with a gap in the list of lags

`arima y, ar(1 3)`, `ma(1 3)`, `ar(2) ma(1 4)`.  Checks: the AR case
against the same model written as a state space (likelihood and
coefficients to seven digits); the MA case against the likelihood
computed from the covariance matrix of the series, apart, with a zero
gradient at tea's estimates.  Not with `sarima()`.

### Two faults found on the way

- **The start of the search in `sspace`.**  The constant of an
  observation equation that also had states started at 0.  With a
  stationary state and a series far from 0 the search could end at a
  unit root with a huge constant, a worse likelihood, and say that the
  information matrix was not positive definite.  It starts at the mean
  of the series now.
- Known, and not changed here: in the covariance form of `sspace` a
  state equation never has a constant, with or without `noconstant`.
  Stata's has one unless `noconstant`.  The comparison and the manual
  write `noconstant` there, so nothing confirmed is affected, but a
  do-file that leaves the option out fits another model in tea than in
  Stata, without a word.  See the decision asked for in the pull
  request.

### The comparison

Block y4, 32 pins.  2065 pins; 2025 confirmed in thirty-one runs; 32
not yet run in Stata; 8 that stand.  The pin on `ar(1 3)` that differed
is now Stata's 0.

## Run 32; sigma in arima's e(b); the covariance form of sspace (v1.6.109)

Run 32 was of 1.6.108: 2025 pins agreed, 41 differed.  Rulings of
2026-12-16: build the constant in a state equation of the covariance
form too; `e(b)` after `arima` as Stata has it.

### Confirmed by run 32

A constant in a state equation of the error form (every log
likelihood, the place of `[s]_cons` in `e(b)`).  The diffuse periods of
`predict`: with a diffuse level and a stationary state beside it, Stata
leaves both states missing in the first period, as tea does.  `arima`
with a gap in the lags: log likelihoods and `predict`.  Eight pins are
estimates where Stata stops before the maximum (three of `sspace` in
the seventh digit, five of `arima` in the fourth, as in block d4); they
are in `stata19.pins` at Stata's value with a tolerance.

### Changed to what Stata does: e(b) and e(V) of arima

Stata's `e(b)` after `arima` has sigma as its last column, and `e(V)`
a row and a column for it; tea's stopped at the coefficients (run 32:
`colsof(e(b))` 4 in Stata, 3 in tea, for `ar(1 3)` with a constant).
tea has the column now.  `_b[]`, `_se[]`, `predict` and the table are
as they were.  A do-file that took `colsof(e(b))` as the number of
coefficients gets one more.  New: `e(se_sigma)`, the standard error of
sigma (tea only).

### Changed to what Stata does: the covariance form of sspace

- **A constant in a state equation**, unless `noconstant`.  Until
  1.6.108 there was none, with or without the option.  A do-file that
  wrote `(u L.u, state)` and gave the observation equation its own
  constant now has two constants where one is identified: write
  `noconstant` on one of them (in Stata the same).  The stored name is
  `_b[s__cons]` for state `s`.
- **The start.**  A transition with a root on the unit circle starts
  diffuse in that direction without an option, as the error form does.
  The option `diffuse` (tea only) still makes every state diffuse.
  Checks against values Stata confirmed for the error form: a level
  with drift -633.07357, a stationary state with a mean -638.67288, a
  level beside an AR(1) -631.5463.

### Two silent failures found on the way, both in the covariance form

- A random walk without `diffuse`: every value of the likelihood was
  refused, and the command printed its starting values as estimates, a
  log likelihood of -1e30, and returned 0.  It fits now (above).
- A model with no error anywhere: log likelihood 0, a table, return
  code 0.  It is error 430 now, as in the error form.

## Run 33; predict after sspace; Stata's coefficient names (v1.6.110)

Run 33 was of 1.6.109: 2037 pins agreed, 43 differed.  Rulings of
2026-12-16 (second set): Stata's names for the coefficients of
`sspace`, tea's kept as aliases; `-version` and `-v`; `e(se_sigma)`
stays; next, `predict` for the observed variables, then a variable in
a state equation.

### Confirmed by run 33

`e(b)` and `e(V)` of `arima` with sigma.  The covariance form of
`sspace`: a constant in a state equation, a random walk and a level
beside a stationary state without an option for the start (every log
likelihood, and the number of columns of `e(b)`).  Three pins of
`arima flow, ar(1) vce(oim)` differ in the fourth digit: Stata stops
before the maximum (at its sigma the likelihood, computed apart, is
lower by 1.6e-6).  They are in `stata19.pins` with a tolerance.

### Changed to what Stata does: e(b) of the covariance form

The probe of run 33 gave Stata's columns for a level with drift:
`lev:L.lev lev:_cons flow:lev /state:var(lev) /observable:var(flow)`.
The state equations come first, then the observation equations, then
the variances.  tea had the observation equations first; it has
Stata's order now, in `e(b)`, `e(V)` and the table.  A do-file that
took a coefficient of the covariance form from `e(b)` by its column
number gets another one; by name nothing changes.

### Stata's names

`_b[lev:L.lev]`, `_b[lev:_cons]`, `_b[flow:lev]`, `_b[lev:e.lev]`, and
for the variances of the covariance form `_b[/state:var(lev)]` and
`_b[/observable:var(flow)]`; `_se[]` the same.  `[lev]_cons` in an
expression is `_b[lev:_cons]`, after any estimation that stores names
with an equation (`[ARMA]L.ar` after `arima`).  In a `constraint` the
form still names the parameter.  tea's names (`_b[lev__cons]`,
`_b[var_lev]`) stay.

### predict after sspace for the observed variables

`xb` (the default, as in Stata; tea asked for `states`), `residuals`,
`rstandard`, with `smethod()`, `equation()` and `rmse()`.  Checks: for
an AR(1) with a mean the one-step `xb` is `arima`'s; the log likelihood
is the sum of the densities of the standardized residuals, to 1e-6,
for a stationary model and, with the term of the diffuse period, for
a local level.  What `rmse()` of `xb` holds (the uncertainty of the
states only, or with the observation error) is asked in block y6 with
a model in which every parameter is fixed.  Not built, and said so:
`rstandard` and `rmse()` of residuals with `filter` or `smooth`;
`dynamic()`.

### The command line

`tea -version` and `tea -v` print the version; they were read as the
name of a do-file.

### Asked of Stata in block y6

A variable in a state equation, not built: the log likelihood and the
estimates of one such model, from which the start of the state can be
found before it is built.

## Run 34; a variable in a state equation; noerror with e. terms (v1.6.111)

Run 34 was of 1.6.110: 2039 pins agreed, 51 differed, 15 were only in
tea's log.  Rulings of 2026-12-16 (third set): the label of an
observation's variance as Stata's; `tea -h` and `tea -help`; `rmse()`
of `xb` to follow Stata; next, a variable in a state equation.

### What run 34 gave

Confirmed: the order of `e(b)` in the covariance form, and the names
`_b[lev:_cons]`, `[lev]_cons`, `_b[/state:var(lev)]` and
`_b[/observable:var(flow)]`.  Nothing on `predict`: the two models the
block used did not run in Stata.

- **`noerror` with `e.` terms: Stata returns 184; tea ignored the
  option.**  An ignored option is a silent failure.  tea returns 184
  now, with a message that says how to write the equation.  (Two
  commands of block y6 had it, both 184; the same models without the
  option ran in Stata in earlier blocks.  Pinned alone in run 35.)
- **Every parameter fixed by a constraint: Stata returns 3200; tea
  fits the model** (there is nothing to estimate, and the filter runs).
  Kept by ruling, 2026-12-16; listed under "More than Stata".

Block y6 is rewritten without the two.

### A variable in a state equation of the error form

`(u L.u x e.u, state)`: the state of period t has the coefficient
times x(t) added, as the constant is.  Checks: a random walk whose
drift is a variable is the regression of the difference on it (the
coefficient, and the log likelihood less the diffuse period's term, to
1e-5); a variable that is 1 is the constant; for a stationary state
the likelihood computed by hand, and apart in numpy, to ten digits.
**Not yet confirmed in Stata**: where a stationary state starts when
its equation has a variable.  tea starts it at the mean it would have
were the variable at its first value for ever.  Run 35 has the log
likelihood and Stata's estimates, from which the start Stata uses can
be told (the candidates differ by 0.8 and by 28 in the log likelihood
of the test model).

### Changed to what Stata does

- The variance of an observation is labelled `var(flow)` in the table
  of the covariance form, as Stata's column name has it; it was
  `var(e.flow)`.  `_b[var_eflow]` stays.

### The command line

`tea -h` and `tea -help` print the help.

## Run 35; Stata's rmse and start; constraints on variances (v1.6.112)

Run 35 was of 1.6.111: 2062 pins agreed, 50 differed.  Rulings of
2026-12-16 (fourth set): a model with every parameter fixed stays;
constraints on the variances of the covariance form, after run 35;
Stata's start for a state with variables, if it differs.

### Confirmed by run 35

`predict` after `sspace`: `xb`, `residuals` and `rstandard` one-step,
`xb` and `residuals` smoothed, and the diffuse period.  The names
`_b[u:L.u]`, `[u]_cons`, `_b[u:e.u]` in the error form.  184 for
`noerror` with `e.` terms.  A random walk with a variable in its state
equation (log likelihood and coefficient).  The order of `e(b)` with a
variable: the lagged state, the variable, the constant, the error.

### Changed to what Stata does

- **`rmse()` of `xb`** is the root of Z P Z' + H: the uncertainty of
  the states and the variance of the observation's error.  tea had
  Z P Z' alone (ruling: follow Stata).  For the local level of the
  Nile, one step ahead in 1920: 143.53, was 74.17.
- **`rmse()` of the residuals** is the same number, with every
  `smethod()`; with `smooth` tea refused it.
- **`rstandard` with `smethod(smooth)` or `(filter)`** is error 184;
  tea said 198.
- **The start of a stationary state whose equation has a variable.**
  Stata's log likelihood for the test model is -635.00071; 1.6.111 gave
  -634.79488, the maximum under another start.  Seven candidate starts
  were maximized apart; one gives -635.00071 and the others are 0.003
  or more away: the period before the sample the state is at the mean
  it has with the variable at its mean over the sample, and the first
  period is one step from there.  tea starts so now.  Run 36 has the
  estimates and a second model, to see it again.

### Open: xb and residuals with smethod(filter)

Stata makes neither (run 35: no variable; the return code is pinned
in run 36).  tea makes both.  They are not in `stata19.pins`.

### Constraints on the variances of the covariance form

`[/state]var(u) = 0.25` fixes a variance; `[/state]var(u) =
0.1*[/observable]var(y)` ties two by a ratio.  Read as relations
between logarithms: several may be combined (one fixed and tied to
another fixes both), one said twice counts once, two that contradict
are refused.  Checks: against the error form with the coefficient of
the error fixed at the root (the log likelihood to 1e-5), for one
fixed, for a ratio, and for both fixed.  With every parameter fixed
the filter runs, as in the error form.  Not built, and said so: a
constraint that mixes a variance with a coefficient, or three
variances.

## Run 36; estat after regress (v1.6.113)

Run 36 was of 1.6.112: 2082 pins agreed, 49 differed.  Rulings of
2026-12-16 (fifth set): `xb` and `residuals` with `smethod(filter)`
stay; a constraint that mixes a variance with a coefficient stays
refused; next, the subcommands of `estat`.

### Confirmed by run 36

- `rmse()` of `xb` and of the residuals after `sspace`, and 184 for
  `rstandard` with `smethod(smooth)` or `(filter)`.
- The start of a stationary state whose equation has variables: the
  log likelihood and the estimates of the first model, the first
  one-step prediction, and a second model with two variables and a
  sample that starts later.
- Constraints on the variances of the covariance form: one fixed, and
  two tied by a ratio (8 pins).

Six pins of block y6 differ and stand: every parameter fixed (1), and
`xb` and `residuals` with `smethod(filter)`, which Stata refuses with
184 and tea makes (5).  Both are under "More than Stata".

### estat: eight subcommands

After `regress`: `vif` (and `uncentered`), `hettest` (fitted values,
`rhs`, a varlist; `normal`, `iid`, `fstat`), `ovtest` (and `rhs`),
`dwatson`, `bgodfrey` (`lags()`, `nomiss0`), `archlm` (`lags()`).
After any estimates: `summarize`, `vce` (and `correlation`).

Each of the six tests was checked against the same statistic computed
apart in numpy from the data, to the digits printed (Longley's data,
16 observations: every statistic and p-value).  Block y8 asks Stata
for the same 31 numbers, and for what it does after robust standard
errors and after weights.

What they do that is tea's own way:
- they rebuild the regression from the data in memory, and stop with
  error 459 if the residuals are no longer the fit's;
- after a regression with weights they are refused ("not built"),
  until Stata's numbers there are known;
- `regress` leaves `e(wtype)` and `e(wexp)` now, as Stata does.

Not built: `estat imtest`, `estat durbinalt`, `estat szroeter`; `small`
of `bgodfrey`; `mtest()` of `hettest`; the `estat` subcommands of the
other estimators.

## Run 37; estat as Stata has it after weights and robust errors; White's test (v1.6.114)

Run 37 was of 1.6.113: 2108 pins agreed, 54 differed.  Rulings of
2026-12-16 (sixth set): after robust or clustered standard errors do
what Stata does; build the tests after weights where Stata runs them,
to its numbers; White's test now, the decomposition of `estat imtest`
when Stata's numbers are there; then `estat` for `ivregress`.

### Confirmed by run 37 (26 of the 31 pins of block y8)

`estat vif`; `estat hettest` with the fitted values, `rhs`, a varlist,
`iid` and `fstat` (and the names `r(df_m)`, `r(df_r)`); `estat dwatson`;
`estat bgodfrey` with one and two lags and `nomiss0`; `estat archlm`;
`estat summarize`; `estat vce` and its `correlation`.

### Changed to what Stata does

- `estat vif, uncentered`: `r(name_#)` of the constant is `_cons`; tea
  said `intercept` (the table still does).
- `estat vif` after `regress, noconstant`: error 301; tea said 198.
- **After `vce(robust)` or `vce(cluster)`**: `estat hettest` is error
  498 and `estat bgodfrey` error 198, as in Stata; tea ran both.
  `ovtest` and `vif` run in both.
- **After analytic weights** `estat vif` and `estat ovtest` are built,
  weighted: Stata's 3.10689 and 5.59605 on the test regression, tea
  3.10689 and 5.59606.  The other tests stay refused after weights
  until their numbers in Stata are known (asked in run 38), and all of
  them after frequency, sampling and importance weights.

### Ramsey's RESET: the sixth digit

Three pins of `estat ovtest` differ from Stata's in the sixth or
seventh digit (5.4550030 against 5.4550147).  tea's number is what
three stable computations give apart: least squares by QR on the raw
powers of the fitted values, on powers about the mean, and on powers
scaled to [0,1].  A regression on raw fourth powers is badly
conditioned, and solving it through the cross-product matrix gives
5.41.  The pins are in `stata19.pins` at Stata's values with a
tolerance of 1e-5.

### White's test

`estat imtest, white`: N R2 of the squared residuals on the
regressors, their squares and cross products.  Stata's `r(chi2)` and
`r(df)` for the test regression on the Nile, 6.621423 and 5, are tea's.
`estat imtest` without the option is refused with a message: the
decomposition is not built.  Run 38 asks Stata for the names and
values of everything it leaves in r().

## Run 38; estat after ivregress; the rest of estat after regress (v1.6.115)

Run 38 was of 1.6.114: 2120 pins agreed, 52 differed, every one a
difference that stands or a pin recorded with a tolerance.  Block y9
agreed whole.  Rulings of 2026-12-17: keep tea's digits of Ramsey's
RESET; after robust standard errors do what Stata does; next, `estat`
after `ivregress`, two-stage least squares first.

### estat after ivregress 2sls

`estat firststage`, `estat endogenous`, `estat overid`, for the
conventional covariance matrix.  Each number was checked against a
separate computation by projection matrices in numpy (two models: one
and two instrumented variables).  Block y10 asks Stata for them, for
the names of what it leaves in r(), and for what it does with as many
instruments as instrumented variables, with `small`, and after
`vce(robust)`.  Not built, and said so: the tests Stata gives after
robust or clustered standard errors; the test of a subset in `estat
endogenous`; the critical values of Stock and Yogo.

`ivregress` leaves `e(instd)`, `e(insts)`, `e(exogr)`, as Stata does,
and `e(exclinst)`, tea's own: the excluded instruments.

### Built to Stata's numbers of run 38

- **`estat imtest`**: the decomposition of Cameron and Trivedi.
  Stata's four statistics on two regressions are reproduced to six or
  seven digits (Longley: 6.8019728, 1.6863367, 2.0812167, 10.569526;
  tea 6.8019726, 1.6863365, 2.0812168, 10.569526).
- **`estat durbinalt`**, and `small`: Stata's 0.6197889, tea's the same.
- **After analytic weights**: `estat hettest` (Stata 2.4466946, and
  1.5680566 with `iid`; tea the same) and `estat dwatson` (0.90199533,
  the same).

### Changed to what Stata does

- `estat archlm` after robust or clustered standard errors: error 198;
  tea ran it.  (`dwatson` and `imtest` run there in both.)
- `estat imtest` after weights: error 101; tea said 198.

### Not built

After frequency weights Stata runs `vif` and `ovtest` (probed in run
38: 3.11183, and F(3, 1871) = 1163.77); tea refuses every `estat` test
after weights other than analytic ones.

## Run 39; robust IV tests; xtivreg reads all it is given (v1.6.116)

Run 39 was of 1.6.115: 2142 pins agreed, 52 differed, every one a
difference that stands or a pin recorded with a tolerance.  Block y10
agreed whole (22 pins): `estat firststage`, `endogenous`, `overid`
after `ivregress 2sls`; the decomposition of `estat imtest`;
`durbinalt`; `hettest` and `dwatson` after analytic weights.  Rulings
of 2026-12-17 (second set): the IV tests after robust standard errors
once Stata's numbers are there; `vif` and `ovtest` after frequency
weights; no Stock-Yogo table; then `xtivreg` with lagged instruments,
then `table`.

### xtivreg: a silent failure, and the operators

- **What stood after the parentheses was not read.**  `xtivreg y (x =
  z) w, fe` fitted the model without `w`, with a table that did not
  show it and return code 0.  Stata reads the exogenous regressors on
  either side.  tea does now.  Any do-file that wrote them after the
  parentheses got another model than in Stata until this release.
- `L.x`, `D.x` and the like in any of the lists were "not found"; they
  are read now.  Checked against the lag made by hand.

### After vce(robust), to Stata's numbers of run 39

- `estat endogenous`: the robust score test and the robust regression
  F.  Stata 1.1230072 and 1.0313378; tea the same.
- `estat overid`: Wooldridge's score test.  Stata 6.2729783; tea the
  same.
Still refused with a message: `estat firststage` after `vce(robust)`,
and all three after clustered standard errors.

### Changed to what Stata does

- `estat overid` with as many instruments as instrumented variables:
  error 498; tea returned 0 with a note.
- `estat overid` leaves Sargan's statistic as `r(score)`, `r(p_score)`
  too.

### After frequency weights

`estat vif` and `estat ovtest`: Stata 3.11183 and F(3, 1871) =
1163.7706; tea 3.11183 and 1163.7688 (the digits of this test: see
v1.6.114).  Checked also against the same regression with the rows
written out by `expand`.

## Run 40; table; estat to Stata's numbers again (v1.6.117)

Run 40 was of 1.6.116: 2153 pins agreed, 52 differed, every one a
difference that stands or a pin recorded with a tolerance.  Block y11
agreed whole (11 pins): the robust tests of `estat endogenous` and
`overid`, `vif` and `ovtest` after frequency weights, and `xtivreg`
with lagged instruments and with regressors after the parentheses.
Rulings of 2026-12-17 (third set): the eighth column of
`r(singleresults)` once known, tea's names kept; `bgodfrey` and
`archlm` after analytic weights to Stata's numbers; `table`, the
one-way and two-way forms first.

### table

`table rowvar [colvar]`, with `statistic()` as often as wanted,
`nformat()`, `nototals`, `missing`; Stata's parentheses and the empty
dimension `()`.  Fifteen statistics.  What it prints is tea's own
layout, not Stata's; the numbers are those of `summarize` on the same
cell (checked in the test).  Stata leaves a collection and nothing in
r(), so the comparison file can pin only that each form runs.

Not built, each with a message: more than one variable to a dimension,
a third dimension, `result`/`var`/`statistic` as a dimension,
`command()`, weights, the other options, `collect`.

### estat, built to Stata's numbers of run 40

- `estat firststage` after `vce(robust)`: the F is the robust one
  (Stata 13.805629; tea the same), and no minimum eigenvalue is left.
- `estat endogenous` after clustered standard errors: the regression F
  alone, with clusters - 1 degrees of freedom (1.0313378, p 0.32707493;
  tea the same).
- `estat hettest` after frequency weights (287.7967259; the same).
- `estat bgodfrey` and `estat archlm` after analytic weights, of the
  residuals as they are (4.7024083 and 0.0215338; the same);
  `durbinalt` built the same way, not yet seen in Stata.
- `r(singleresults)` has Stata's eighth column, missing as in the two
  cases Stata showed; what it holds elsewhere is not known.

Still refused with a message: `estat firststage` and `estat overid`
after clustered standard errors.

## Run 41; xtivreg, re (v1.6.118)

Run 41 was of 1.6.117: 2166 pins agreed, 52 differed, every one a
difference that stands or a pin recorded with a tolerance.  Block y12
agreed whole (13 pins): the robust F of `estat firststage`, `estat
endogenous` after clustered standard errors, `hettest` after frequency
weights, `bgodfrey`, `archlm` and `durbinalt` after analytic weights,
and the six forms of `table`.  Rulings of 2026-12-17 (fourth set):
nothing more of `table` until a do-file needs it; its layout stays;
next, `xtivreg, re`.

### xtivreg, re

`xtivreg y [exog] (endog = instruments) [, re ec2sls nosa]`: the
random-effects estimator, G2SLS by default and EC2SLS with `ec2sls`;
`nosa` for the Baltagi-Chang variance components.

Checked against the example in Stata's manual ([XT] xtivreg: wages on
tenure, 19,007 observations in 4,134 panels of 1 to 12 years; the
data here from the copy in R's sampleSelection package).  tea
reproduces the numbers printed for the three fits (the variance
components, the coefficients and standard errors, the Wald statistics
and the R-squared; of the nosa fit, four of the six coefficients were
compared):

| | sigma_u | sigma_e | tenure | its s.e. | Wald chi2(5) |
|---|---|---|---|---|---|
| G2SLS | .36582493 | .63031479 | .1391798 | .0078756 | 1446.37 |
| EC2SLS | .36582493 | .63031479 | .064822 | .0025647 | 2721.92 |
| G2SLS, nosa | .36535633 | .63020883 | .1391859 | .007873 | 1446.93 |

and the three R-squared of each (.0664, .2098, .1463; .0898, .2608,
.1926).  What the example settles, beyond what the manual says in
words:

- the between regression that gives sigma_u is the unweighted one, on
  the panel means, one row a panel; its squared residuals are then
  weighted by the panel lengths;
- the trace in the Swamy-Arora denominator is taken over the panel
  means of the regressors, with weights T and T squared;
- the EC2SLS instruments are the within-transformed ones, their panel
  means, the constant and 1 - theta;
- the variance uses the residual mean square of the transformed
  equation over N - K; the between R-squared is over the panels.

Block y13 (27 pins) puts the same on the Grunfeld panel, balanced, with
panels of different lengths, and with a regressor that does not vary
within the panels; not yet run in Stata.

### Three differences from Stata in xtivreg, now gone

- **`xtivreg` with no option was refused** ("only the fe estimator is
  implemented").  Stata's default is `re`; tea's is now too.
- **The order of the coefficients.**  Stata lists the endogenous
  regressors first; tea listed the exogenous ones first, in the table
  and in `e(b)`.  Nothing that reads `_b[name]` saw it.
- **`xtivreg, fe` reported t statistics.**  Stata reports z unless
  `small` is given.  The coefficients and standard errors are as they
  were; the p-values and the confidence limits of the table move
  slightly, and `test` after it gives a chi-squared.  `small` gives
  the t table and an F.  `vce(robust)` is accepted as `robust` was.

### Also

- `: colnames M` and `: rownames M` (and the `fullnames`), for a matrix
  of tea's and for `e(b)`, `e(V)`.  They were "not supported".
- `estat overid` after clustered standard errors returns 498, as Stata
  does (run 41); it was 198.

Not built, each with a message: `xtivreg, be` and `fd`; with `re`,
`vce(robust)` and `small`; `predict` after `xtivreg` with `ue`, `xbu`,
`u`, `e`; `estat firststage` after clustered standard errors.

## Run 42; the rest of xtivreg (v1.6.119)

Run 42 was of 1.6.118: 2188 pins agreed, 57 differed: the 52 that stand
or carry a tolerance, and five of block y13.  Rulings of 2026-12-17
(fifth set): the three changes to `xtivreg` of 1.6.118 stay; the rest
of `xtivreg, re` to Stata's numbers; then `cross`, `stack`, `xpose`.

### The five pins that differed, and what they showed

- **sigma_e with a regressor that does not vary within the panels**
  (three pins).  On the balanced Grunfeld panel Stata's sigma_e with
  such a regressor is the one without it: the divisor is N - n less
  the regressors the within regression keeps.  Stata's manual gives N
  - n - K + 1 with K counting every regressor, and its example (panels
  of different lengths) is reproduced only with that.  tea takes the
  first on a balanced panel and the second otherwise.  The two cases
  differ in two ways, balance and the regressor being a factor
  variable; block y14 separates them.
- **The EC2SLS instruments** (two pins).  They are the within
  transforms with the overall mean put back, the panel means, and 1 -
  theta.  1.6.118 had a constant among them besides.  In the manual's
  example two instruments do not vary within the panels, their first
  form is a constant, and the two sets span the same space; on panels
  of different lengths without such an instrument they do not.  tea
  now reproduces both.

### Built to the probes of run 42

| | Stata | tea 1.6.119 |
|---|---|---|
| `re vce(robust)`: s.e. of value, capital, _cons; chi2 | .02523559 .04395845 58.226254; 48.4741 | the same |
| `re small`: F, df | 257.856352, (2, 188) | the same |
| `predict` after `re`: sd of ue, xbu, u, e | 114.622890 216.438924 103.712801 52.505732 | the same |
| `fe`: sigma_u, corr, F_f, chi2 | 137.44604 -.78397049 31.396079 1757.4926 | the same |
| `fe vce(robust)`: s.e. | .02552553 .03630739 27.207397 | the same |
| `estat firststage` after cluster: F(3, 14) | 13.805629 | the same |

- `re`: `e(theta)` on a balanced panel and `e(thta_*)` otherwise, as
  Stata; `e(df_rz)`, `e(N_clust)`, `e(Tcon)`, `e(vce)`.  The bare word
  `robust` is refused with `re`, as in Stata (198).
- `fe`: every scalar Stata's `e()` showed (24), and the header of the
  table.  With them the fe example of Stata's manual is reproduced:
  sigma_u .70661941, sigma_e .63029359, rho .55690561, corr -0.6843,
  R-squared between .1304 and overall .0897, within missing, Wald
  chi2(4) 147926.58.
- **The robust standard errors of `xtivreg, fe` were too large**, by
  2.8 per cent on the Grunfeld panel.  The factor was G/(G-1) times
  (N-1)/(N-K-G); Stata's is G/(G-1) times (N-1)/(N-K).  Never compared
  before: tea wrote the option `robust`, which Stata refuses for
  `xtivreg`, and `vce(robust)` came in 1.6.118.
- `predict` after `xtivreg`: `u`, `e`, `ue`, `xbu`.  After `fe` they
  are built the same way and not yet seen in Stata (block y14).

### Not known yet, probed in block y14

The Wald statistic of `fe` under `vce(robust)` (tea leaves it out: the
clustered variance is singular over the constant); what `fe small`
leaves in `e()`; `re` with `small` and `vce(robust)` together.

Not built, each with a message: `xtivreg, be` and `fd`; `vce()` other
than conventional and robust.  `xtivreg, fe` stops on a regressor or
instrument that does not vary within the panels, where Stata omits it.

## Run 43; cross, stack, xpose (v1.6.120)

Run 43 was of 1.6.119: 2219 pins agreed, 53 differed: the 52 that stand
or carry a tolerance, and one of block y14.  Rulings of 2026-12-17
(sixth set): the word `robust` after `xtivreg, fe` stays, under "More
than Stata"; `fe` omits a variable that does not vary within the
panels, as Stata does; `cross`, `stack` and `xpose`.

### The one pin that differed

`y14.inv.unb.factor`: `xtivreg ..., re` on panels of different lengths
with a regressor that does not vary within them, written `i.big`.
Written `big`, the two programs agree (sigma_e 56.095428).  Written
`i.big`, Stata's sigma_e is 56.279650: the divisor N - n - K + 1 has K
one larger, the base level of the factor variable being counted among
the regressors.  So the question block y14 put is answered: the
divisor of sigma_e is the manual's on panels of different lengths and
N - n less the within regressors on a balanced panel, and it is the
balance that decides, not the notation.  What remains is this pin: in
Stata the same model has two values of sigma_e according to how the
regressor is written, and tea has the one of the plain spelling for
both.  Not in `stata19.pins`; a ruling is asked.

### cross, stack, xpose

- `cross using FILE`: every row of the data with every row of the
  file.  The rows of the data run through within each row of the file,
  the order of the listing in Stata's manual.
- `stack varlist [if] [in], {into(newvars) | group(#)} clear [wide]`.
  All five listings of the manual's examples are reproduced.  Without
  `clear` the return code is 4; Stata asks for confirmation when it is
  run by hand.
- `xpose, clear [varname format format(%fmt) promote]`.  The manual's
  example is reproduced, there and back.  **One difference that
  stands**: Stata's `xpose` stores `float` unless `promote` is given,
  so a value that a float does not hold exactly (57.2) comes back as
  its nearest float; tea has one numeric type and keeps the value.
  `promote` is accepted and changes nothing.

Block y15 has 26 pins on them and on the three items below, not yet
run in Stata.

### xtivreg, to the probes of run 43

- **`fe` omits a regressor or instrument that does not vary within the
  panels** (ruling).  Stata: return code 0, the coefficient of `value`
  .25737138, `e(df_rz)` 178, and `e(b)` named `value capital o.y14big
  _cons`.  tea has all four; `: colnames e(b)` now writes `o.name` for
  an omitted coefficient after any estimator.  Until 1.6.119 tea
  stopped ("Z'Z singular").
- `fe vce(robust)`: `e(chi2)` 85.717976 and `e(rank)` 2.  The
  clustered variance is singular over the constant; Stata's statistic
  is the Wald test of the last two of the three coefficients.  tea
  takes the coefficients from the last and leaves one out when its
  variance given those kept is nil.  `e(F_f)` stays, as in Stata.
- `fe small`: `e(F)` 228.83851 and `e(F_p)`, the Wald statistic of the
  slopes over their number, F(2, 154); no `e(chi2)`.
- `re small vce(robust)`: `e(df_r)` is 10, the number of panels.

Not built, each with a message: `xtivreg, be` and `fd`; `vce()` other
than conventional and robust.

## Run 44 (v1.6.121)

Run 44 was of 1.6.120: 2245 pins agreed, 53 differed: the 52 that stand
or carry a tolerance, and `y14.inv.unb.factor`.  Block y15 agreed whole
(26 pins): `cross`, `stack` and `xpose` on the examples of Stata's
manual, and `xtivreg, fe` with a variable that does not vary within the
panels, under `vce(robust)` and with `small`.  Rulings of 2026-12-17
(seventh set): the divisor with a factor variable is not imitated;
`xpose` keeps every value in full; `program define` waits.

### A difference that stands: sigma_e with a factor variable

`xtivreg, re` on panels of different lengths: the divisor of sigma_e
squared is N - n - K + 1.  When a regressor is written as a factor
variable (`i.big`), Stata's K counts the base level too, so the same
model has two values of sigma_e in Stata, 56.095428 written `big` and
56.279650 written `i.big`.  tea has the first for both.  (Ruling,
2026-12-17; pin `y14.inv.unb.factor`, the thirteenth difference that
stands.)

### Three things the probes showed

- **`stack` without `clear` runs** in Stata when a do-file is run in
  batch (return code 0); the confirmation the manual describes is for
  the command typed at the keyboard.  tea returned 4; it now runs, and
  `clear` is accepted and not needed.
- **`xtivreg, re small vce(robust)`**: `e(df_rz)` is 10 as `e(df_r)`
  is; tea had 164.
- **`xpose` and float.**  1.6.120 recorded that Stata's `xpose` stores
  float unless `promote` is given, from the manual.  The one probe of
  run 44 came back `double`.  Whether a value that a float does not
  hold exactly differs between the two programs is therefore not
  known; block y16 asks.  The ruling holds either way: tea keeps the
  value in full.

`xtivreg, fe small vce(robust)` was probed as well (F 82.21886, rank 2)
and tea 1.6.120 already had Stata's numbers.

Block y16 (4 pins and probes) is not yet run in Stata.

## Run 45 (v1.6.122)

Run 45 was of 1.6.121: 2249 pins agreed, 53 differed, and every one of
the 53 is a difference that stands or a pin with a tolerance.  Block
y16 agreed whole.  Rulings of 2026-12-17 (eighth set): `stack` runs
without `clear`, as Stata does; no new command is queued.

With this run every result `compare.do` prints is either confirmed in
Stata (2287 of 2302) or one of the fifteen that stand (thirteen
differences and the two of `ucm`).  Nothing is waiting for a run.

### xpose: no difference after all

1.6.120 recorded, from Stata's manual, that `xpose` stores float unless
`promote` is given, and the ruling was to keep full precision and list
the difference.  Run 45 tried it three ways (variables entered as
double, as float, and with `promote`): Stata's new variables were
`double` each time and 57.2 came back as 57.200000000000003, tea's
value to the last digit.  There is no difference to list.

### xtivreg, re vce(robust): e(df_rz)

Stata's `e(df_rz)` is 10, the number of panels, under `vce(robust)`
without `small` as with it; tea had N less the slopes.  Corrected.
The pin `y16.re.robust.dfrz` is in `stata19.pins` at the values of
Stata's probe (10, rank 3, chi2 132.37182), which are tea's.
