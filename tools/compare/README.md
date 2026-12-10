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
2. `compare.do` in tea: about 1090 pins, a few seconds.  The log starts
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
| e8-e9 | stored degrees of freedom of `xtreg`; inference under clustered standard errors |
| e1-e7 | panels with holes: `xtreg` fe, re, be, robust and cluster; `hausman`; `areg`; lags across gaps; `test` and `lincom` after re |
| f1-f8 | factor variables: levels and base, `ib#.` `ib(last)` `ibn.`, interactions with and without main effects, the sample's levels, which collinear variable is dropped, `test` and `testparm`, `margins` |
| g1-g4 | `tabulate`: one and two variables, `chi2` `lrchi2` `V`, weights, `missing`, `generate()` |
| h1-h8 | `merge` m:1, 1:m, 1:1, `keep()` `keepusing()` `assert()` `update` `replace`, the uniqueness checks; `reshape` wide and long, a string j, what it refuses |
| i1-i4 | `var`: stored results, coefficients, lag lists, `dfk`, `small` |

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

`stata19.pins` holds the results confirmed in Stata so far: 1093 of the
1189 that `compare.do` prints, from nine runs in StataNow 19.5 on
2026-12-09 and 2026-12-10.  `make compare-test` runs `compare.do` in tea
and checks each of them; it is part of `make gate` and of CI, so tea cannot drift from a
confirmed result unnoticed.

The log also has a `CURRENTDATE` line with `c(current_date)` as each
program writes it; `pins.py` says whether the two logs agree on it.
(They did on 2026-12-10.  The blank tea puts in front of a one-digit
day is still to be seen in a run made before the 10th of a month.)

Block k (44 pins, v1.6.76) is not there yet: how `import delimited` and
`import excel` decide that a column is text, and what they leave in it.
Some of tea's answers there are guesses until Stata has been asked.

Nor is block l (51 pins, v1.6.77): a missing value as a condition
(`keep if x`, `. & 1`, `!.`, `cond(., a, b)`), the return code of 34
expressions that mix strings and numbers (109 in tea for the 30 that
are mismatches), string duplication, and a macro of 900 words.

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
