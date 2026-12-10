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
2. `compare.do` in tea: about 390 pins, a second or two.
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

Every block runs under `capture noisily`, so a command one program lacks
costs that block's pins and nothing else.

## Reading the result

A pin that differs is one of three things, and only the log can say which:

- a bug in tea;
- a convention: the two programs compute a defensible but different
  quantity (a degrees-of-freedom correction, a percentile rule);
- a result tea does not store, which shows as `.` on tea's side.

Known before the first run: tea's `xtreg, fe` reports no `_cons`, so
`b4.fe.b._cons` and `b4.fe.se._cons` are `.` in tea's log.

The time-series and state-space estimators have their own, older check
scripts (`tools/stata_check_*.do`), which run in Stata only and are read
against tea's tests 69 to 74.
