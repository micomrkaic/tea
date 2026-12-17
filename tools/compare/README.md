# Comparing tea with Stata

One do-file, `compare.do`, is run once in tea and once in Stata.  It prints
every result worth comparing on a line of its own (`PIN name value`), and
`pins.py` lists the pins on which the two logs disagree.

You need your own licensed copy of Stata.  Nothing here reads, ships or
depends on Stata's files; the comparison is between what the two programs
print for the same documented commands on the same data.

## Run it

From an empty working folder (the commands write a few files there):

    tea /path/to/tea/tools/compare/make_data.do
    tea /path/to/tea/tools/compare/compare.do > tea.log 2>&1
    stata-se -b do /path/to/tea/tools/compare/compare.do
    python3 /path/to/tea/tools/compare/pins.py tea.log compare.log

1. `make_data.do` runs in tea only.  It writes tea's bundled datasets as
   `.dta` files, so both programs read the same numbers.
2. `compare.do` in tea: about 1900 pins, a few seconds.  The log starts
   with `TEAVERSION` and the version of the tea that wrote it.  `pins.py`
   compares that with the `VERSION` file of the checkout it is run from
   and says so if they differ, which means the `tea` on the PATH is not
   the one just built.  (Run 7 was lost that way: `sudo make install`
   installs under root's home, not yours.  `make install` needs no
   sudo.)
3. `compare.do` in Stata, batch mode.  Stata writes `compare.log` in the
   working folder.  (`stata-mp` or `stata` in place of `stata-se` as
   installed; from the Stata window, `do compare.do` with a log open does
   the same.)
4. `pins.py` prints the pins that differ, the pins only one side printed,
   and a count per block.  `--all` lists the agreeing pins too; `--tol`
   changes the tolerance (default 1e-7, relative).

## What is in it

| Block | Covers |
|---|---|
| a1 | missing values in comparisons, `missing()` |
| a2 | `by:` with `_n`, `_N`, subscripts, running sums |
| a3 | `egen`: total mean sd median min max count pctile iqr rank group tag row* |
| a4 | `summarize, detail`, unweighted and with fweight and aweight |
| a5 | numeric, string and date functions |
| a6 | `recode` |
| a7 | `by: keep if`, `by: drop if` |
| a8 | `collapse`: every statistic, weights, `if` |
| a9 | `correlate`, `ttest` (one-sample, paired, two-sample, unequal) |
| a10 | `export delimited` / `import delimited` round trip |
| b1 | `regress`: classical, robust, cluster, noconstant, aweight, fweight, `test`, `lincom`, `predict` |
| b2 | `ivregress 2sls`: classical, robust, cluster |
| b3 | `areg`: classical, robust, cluster |
| b4 | `xtreg` fe, re, be; `hausman` |
| c1-c3 | `logit`, `probit`, `poisson`, with robust |
| d1-d6 | `newey`, `dfuller`, `pperron`, `arima`, time-series operators |
| d7 | the three `arima` models again with Stata's convergence tolerances tightened: its coefficients then are tea's (run 17) |
| e8-e9 | stored degrees of freedom of `xtreg`; inference under clustered standard errors |
| e1-e7 | panels with holes: `xtreg` fe, re, be, robust and cluster; `hausman`; `areg`; lags across gaps; `test` and `lincom` after re |
| f1-f8 | factor variables: levels and base, `ib#.` `ib(last)` `ibn.`, interactions with and without main effects, the sample's levels, which collinear variable is dropped, `test` and `testparm`, `margins` |
| g1-g4 | `tabulate`: one and two variables, `chi2` `lrchi2` `V`, weights, `missing`, `generate()` |
| h1-h8 | `merge` m:1, 1:m, 1:1, `keep()` `keepusing()` `assert()` `update` `replace`, the uniqueness checks; `reshape` wide and long, a string j, what it refuses |
| i1-i4 | `var`: stored results, coefficients, lag lists, `dfk`, `small` |
| j1 | `c()` values |
| k1-k4 | `import delimited` and `import excel`: which columns are text; `display` with a format of the wrong kind |
| l1-l3 | a missing value as a condition; strings where numbers are needed; long macros and literals |
| m1-m10 | `ipolate`; `duplicates tag`, long strings in `isid` and `duplicates`; `label define` options; extended macro functions and stored results inside a line; `xtset` through `sort`, `drop`, `rename`; `xtreg` without `fe`/`re`; `e(sample)` after `sort` and `drop`; `xtsum`; `pwcorr`; the `xtset` of a file Stata saved |

| n1-n3 | a comment line with the continuation mark on it; `xtreg` with a regressor that does not vary within panels (fe and re); numbers below one under `%g` |

| o1-o6 | a number written into a macro (`%18.0g`); `display` with no format (`%10.0g`) and the format at its edges; a panel command, `predict`, `in` and `_n` when the rows are not in panel order; `egen double`; stored results at sixteen digits, compared as text |
| p1 | `exit` in a do-file (it ends that do-file; in a loop; with a code; nested); a brace inside a string |
| q0-q7 | first comparison of `xtabond`, `xtivreg, fe`, `tsfilter hp` and `bk`, `ucm`, `sspace`, `dfactor`, and of `encode`, `decode`, `destring`, `tostring`, `gsort`; `_b[]` of a name that is not there. Every estimation is under `capture`, with its return code as a pin |
| r1 | `while` |
| t1 | `matrix`: a copy of `e(b)`, `e(V)` and `r(gstats)`, elements, `rowsof()`, `colsof()` |
| t2 | what the VAR follow-ups leave: `e(b)`, `e(V)`, `e(Sigma)` of `var`; the vectors of `vecrank`; `e(b)` of `lpirf`; the irf file |
| u1 | `expand`, `fillin`, `tsfill`, `xtile`, `split` |
| v1 | the estout package: `estpost tabstat`, `estadd matrix`, `eststo`, `esttab` with `cells()`; a matrix times or divided by a number |
| w1 | `histogram`: bins, widths, scales and `r()` results; the return codes of `scatter`, `line`, `tsline`, plots joined by `\|\|`, weights, `by()`, `graph bar` |
| w2 | the bins of a histogram through `twoway__histogram_gen, gen()`: rows, centers, heights (Stata leaves nothing in `r()`) |
| x1 | `kdensity`: each kernel at given points, the default width, the points, weights, `r()` |
| x2 | `in` ranges beyond the data, at 0, backward and negative; value labels after `import delimited, clear` |
| y1 | do-file arguments and locals, `#delimit` in a block, `tsappend`, `predict` after `arima`, `joinby`, `pctile`, `_pctile`, `xtabond` with robust standard errors (Windmeijer), the return codes of range plots, `yaxis(2)`, short option names, `graph save` |
| y2 | `sspace` in the error form: a local level, the Hodrick-Prescott filter by a constraint on a ratio held in a scalar, a regressor, a lag of the dependent variable, a stationary state; `predict, states smethod(smooth) rmse()`; `estat ic` |
| y3 | `sspace` with roots on the unit circle and inside it together; `predict, states` with `smethod(onestep)`, `filter`, `smooth`, and `if` |
| y4 | a constant in a state equation of `sspace`; the diffuse periods of `predict`; `arima` with a gap in the list of lags |
| y16 | `stack` without `clear`; `xtivreg` with `small` and `vce(robust)`; the storage type `xpose` gives |
| y15 | `cross`, `stack` and `xpose` on the examples of Stata's manual; `xtivreg, fe` with a variable that does not vary within the panels, its chi2 under `vce(robust)`, its F with `small`; `re` with `small` and `vce(robust)` |
| y14 | `xtivreg`: `vce(robust)` and `small` with `re`, `e(theta)`, `predict`'s `u`, `e`, `ue`, `xbu`; the stored results and robust standard errors of `fe`; a regressor that does not vary within panels of different lengths, and as a factor variable; `estat firststage` after clustered standard errors |
| y13 | `xtivreg, re`: G2SLS, EC2SLS and `nosa`, on balanced panels, on panels of different lengths and with a regressor that does not vary within the panels; `re` as the default; the order of `e(b)`; `z` after `fe` and `t` with `small`; `estat overid` after clustered standard errors (498) |
| y12 | the robust F of `estat firststage`; `estat endogenous` after clustered standard errors; `hettest` after frequency weights; `bgodfrey`, `archlm`, `durbinalt` after analytic weights; `table` (that it runs) |
| y11 | `estat endogenous` and `overid` after `vce(robust)`; `estat vif` and `ovtest` after frequency weights; `xtivreg` with time-series operators and regressors after the parentheses |
| y10 | `estat` after `ivregress 2sls`: `firststage`, `endogenous`, `overid`; after `regress`: the decomposition of `imtest`, `durbinalt`, `hettest` and `dwatson` after analytic weights |
| y9 | `estat` after `regress`, second part: after robust standard errors, after analytic weights; White's test |
| y8 | `estat` after `regress`: `vif`, `hettest`, `ovtest`, `dwatson`, `bgodfrey`, `archlm`; `estat summarize`, `estat vce` |
| y7 | constraints on the variances of the covariance form of `sspace`: one fixed, two tied by a ratio |
| y6 | `predict` after `sspace` for the observed variables (`xb`, `residuals`, `rstandard`); Stata's names of the coefficients; the order of `e(b)` in the covariance form; `noerror` with `e.` terms; a variable in a state equation |
| y5 | `e(b)` and `e(V)` of `arima` with sigma; the covariance form of `sspace`: a constant in a state equation, a random walk and a level beside a stationary state without `diffuse` |
| s1 | `input`, `append`, `levelsof`, `ds`, `tempvar` |

`pins.py` warns when either log lacks the last pin, `z.done`: that run
stopped part way, and every pin after the stop is missing from it.

Block m10 needs both programs: Stata saves `m10_from_stata.dta` in the
working folder and tea, run afterwards, reads it.  tea prints that pin
only when the file is there, so the first run in an empty folder lists it
under "only in the reference".

Blocks e to i write three small files, `cmp_firms.dta`, `cmp_holes.dta`
and `cmp_1935.dta`, in the working folder.

Every block runs under `capture noisily`, so a command one program lacks
costs that block's pins and nothing else.

## Reading the result

A pin that differs is one of three things, and only the log can say which:

- a bug in tea;
- a convention: the two programs compute a defensible but different
  quantity (a degrees-of-freedom correction, a percentile rule);
- a result tea does not store, which shows as `.` on tea's side.

## What has been confirmed

`stata19.pins` holds the results confirmed in Stata so far: 2282 of the
2301 that `compare.do` prints, from forty-four runs in StataNow 19.5
between 2026-12-09 and 2026-12-17.  Not there: block y16 (4 pins, added
in 1.6.121), not yet run in Stata; thirteen differences that stand
(which collinear regressor is omitted, 2; the divisor of sigma_e in
`xtivreg, re` when a regressor is a factor variable, 1; on purpose, `display` with a
format of the wrong kind, 2, `xtabond` without `noconstant`, 1, and a
matrix subscript out of range, 1; and what tea does and Stata does
not: `sspace` with every parameter fixed, 1, and `predict`'s `xb` and
`residuals` with `smethod(filter)` after `sspace`, 5) and the local
linear trend of `ucm`, where Stata stops short of the maximum (2).
Block v1 needs the estout package in Stata (`ssc install estout`).
The eleven ARIMA results of block d4 are in the file with a tolerance:
block d7 showed that they are Stata's stopping point.  Block m10 is
confirmed but not listed: tea prints it only when the file Stata saved
is in the folder, so run the two programs twice in a new folder to see
it.

The log also has a `CURRENTDATE` line with `c(current_date)` as each
program writes it; `pins.py` says whether the two logs agree on it.
(They did on 2026-12-10.  The blank tea puts in front of a one-digit
day is still to be seen in a run made before the 10th of a month.)

Four pins added after run 10 are not there yet: two on a numeric format
given to a string in `display` (block k4), and two that replace pins
which used such a format.

The other two pins not there are a known difference: `regress invest value
capital dvc` with `dvc = value - capital` (f11.dvc.a, f11.dvc.b) omits
`dvc` in Stata and `capital` in tea.  What is left of the two after
`value` is in is the same number in exact arithmetic; the two programs'
floating-point sums fall on opposite sides.  Of the 61 unweighted
`regress` models with collinear regressors compared so far, these are
the only two.

After a new run, add the pins that agree (or that Stata settles) to
`stata19.pins`.  Only the `PIN` lines of a log belong there: a Stata log
opens with the license holder and serial number, which should not go
into the repository.  A line may end in `tol=1e-3` to give a pin its own
tolerance; block d4 (`arima`) uses that, because the two optimizers stop
a few parts in 100,000 apart while agreeing on the likelihood.

## What is not covered yet

`xtivreg`, `xtabond`, `irf`, `lpirf`, graphs, and the state-space
estimators (`ucm`, `sspace`, `dfactor`), which have the older Stata-only
scripts `tools/stata_check_*.do`.

## Probes

A probe is a do-file for Stata alone.  It asks one question that the
pins cannot, and prints the answer on lines that start with `PROBE`.

    stata-se -b do /path/to/tea/tools/compare/probe_graphbar.do
    grep '^PROBE' probe_graphbar.log

`probe_graphbar.do`: of what does `graph bar (percent), over(a)
over(b)` take its percentages -- all rows, the outer group or the inner
one?  The graph is exported as SVG, the file is read whole with
`fileread()`, and the pieces of it that draw a rectangle, a path or a
text are printed beside the three candidates.  It needs `grunfeld.dta`
in the folder, which `make_data.do` writes.

`compare.do` itself prints a few `PROBE` lines, where the question is
what Stata does with something tea refuses or does otherwise on
purpose; they are not pins and `pins.py` does not read them:

    grep '^PROBE' compare.log

## Other do-files

`pins.py --plain a.log b.log` compares the `PIN` lines of any two logs,
without the checks that belong to `compare.do`.  A project's own
do-files can be compared between the two programs that way: print what
matters as `PIN name value [value ...]`.
