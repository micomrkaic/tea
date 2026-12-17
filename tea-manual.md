# Introduction

## What `tea` is

`tea` is a C17 program that runs as either an interactive REPL or a
batch processor for do-files. It does the data manipulation and
econometrics that most applied economists do most days — and nothing
else. No Bayesian inference, no machine learning. For
those, escape to Python or R; see
the "Escape hatches" chapter.

`tea` is inspired by Stata, and its design priority is *fidelity to
Stata's documented conventions in the overlapping subset*. The aim is
that a do-file written for `tea` also runs in Stata with the same
results, apart from the documented differences; that is a design goal,
not a guarantee. Where Stata’s behavior
includes a footgun (`if x > 5` includes missing values, for instance,
because missing sorts above every number), `tea` keeps the footgun. That
choice is deliberate: it lets data-prep work carry over,
even if you eventually move to Stata or R for the final analysis.

## Notices

`tea` is an independent open-source project. It is not affiliated
with, endorsed by, or sponsored by StataCorp LLC. *Stata* is a
registered trademark of StataCorp LLC and is used in this manual only
to describe what `tea` is modelled on. `tea` contains no StataCorp code
or documentation. Statements here about how Stata behaves are the
author's reading of its published documentation and observed
behaviour; they are not made, reviewed or certified by StataCorp, and
`tea` is not certified as compatible with any Stata release.

`tea` comes with no warranty (GPLv3, sections 15 and 16). Check any
result that matters against an independent source.

The bundled `weo` dataset is IMF data. Source: International Monetary
Fund, World Economic Outlook Database, October 2026,
<https://data.imf.org/Datasets/WEO>. It is redistributed under the
Data section of the IMF's Copyright and Usage terms, and has been
transformed for bundling (annual series, long panel, lower-cased
variable names, values rounded to three decimals). Its inclusion does
not imply that the IMF endorses `tea`. Third-party software licences
are listed in `THIRD_PARTY_NOTICES.md`.

## What `tea` is not

`tea` v1.0 did not implement graphics; since v1.6.6 it has `scatter`,
`line`, `histogram`, multi-series `twoway` (with lowess), `graph box`,
and `graph combine`, all on a dependency-free SVG engine.  Since v1.6.35 it has a
macro time-series inference tier (`newey`, unit-root tests, filters,
`var`, `vecrank`, impulse responses), and since v1.6.36 a state-space
tier: `ucm` (unobserved components, including damped stochastic
cycles), exact-ML `arima` (including multiplicative seasonal models
via `sarima()`), `dfactor` (multi-factor dynamic-factor models with
optional AR(1) idiosyncratic errors), `sspace` (general linear
state-space models with stationary or diffuse initialization), and
Stata's `constraint` language.  The panel tier includes `areg`
(absorbed fixed effects), `xtivreg` (panel IV, random and fixed effects), and `xtabond`
(Arellano-Bond dynamic panel GMM).  Still not implemented: GARCH,
mixed-effects models, survival analysis, structural breaks, VEC
estimation (beyond `vecrank`), Bayesian inference, or machine
learning. It also does not
implement Stata’s full programming language — `tea` has macros, loops,
and `capture`, but no `program define`, no `syntax` parser, no Mata.

The `shell` command makes it easy to bridge to Python or R when you need
any of the above. See the "Escape hatches" chapter.

## Design choices, locked

- **Storage** is one of two types: `double` (numeric, with the full
  Stata missing-value algebra) or string. Stata’s `byte`, `int`, `long`,
  `float` are cosmetic on read and compressed back on write of `.dta`
  files.

- **Multiple frames** are supported. Each has its own sort state and
  panel/time settings.

- **`by:` is strict**. It errors if the data isn’t sorted; `bysort`
  sorts first.

- **`reshape` is in-place**. Use `frame copy` first if you want to keep
  the original.

- **`m:m` merges are rejected**. They are almost never what the user
  actually wants.

- **C17**, no novelties. Toolchain stability over newer-standard
  ergonomics.

# Installation

## Build from source

``` bash
git clone https://github.com/micomrkaic/tea
cd tea
make
make install        # optional: ~/.local/bin, no sudo
```

The build produces `./tea` in the project root; invoke it directly, or
run `make install` to place it (with `tea-decaf` and `tea-qt` when
built, and the `man` page) under `~/.local`.  `make install
PREFIX=/usr/local` installs system-wide; `make uninstall` reverses it.
The binary is self-contained — help text and the bundled datasets are
compiled in — so it runs from any directory.

## Dependencies

You need a C17 compiler (`gcc` 8+ or `clang` 7+) and the following
libraries with their development headers:

<div class="center">

| Library       | Why                                                   |
|:--------------|:------------------------------------------------------|
| `libreadline` | line editing, history, tab completion in the REPL     |
| `libopenblas` | matrix kernels                                        |
| `liblapacke`  | LAPACK C interface (regression, ARIMA, IV)            |
| `libgsl`      | distributions for $p$-values and confidence intervals |
| `libreadstat` | Stata `.dta` (and SAS / SPSS) I/O                     |

</div>

On Debian / Ubuntu:

``` bash
apt install libreadline-dev libopenblas-dev liblapacke-dev \
            libgsl-dev libreadstat-dev
```

On macOS (Homebrew):

``` bash
brew install readline openblas lapack gsl && make deps-readstat
```

Run `make check-deps` after installing to verify every required header
is reachable. If any dependency is missing, that target reports which
one and the install command to use.

## Sanity check

``` bash
./tea --version          # prints "tea X.Y.Z — tiny econometric assistant"
./tea tests/demo.do      # batch: runs a short demo (no errors expected)
make test                # full regression suite
```

If `make test` reports every test passed (`tea regression: N/N
passed`), your build is correct.

## Running interactively

Start the REPL by invoking `tea` with no arguments:

``` bash
$ tea
        (  (
         )  )      tea X.Y.Z — tiny econometric assistant
      .........    Free easy data analysis
      |       |]   GPLv3 · Mico Mrkaic · github.com/micomrkaic/tea
      \       /
       `-----´     type help · sysuse dir for practice datasets · Ctrl-D exits
. _
```

History is persistent at `~/.tea_history` (capped at 2000 lines).
Readline editing is available throughout: arrow keys, Ctrl-A/E/K/U/W,
Ctrl-L to clear, Up/Down history.  Tab completes command names at the
start of a line, dataset names after `sysuse`, and variable names
elsewhere.  `help` lists commands grouped by theme, `help TOPIC` (e.g.
`help timeseries`) shows one theme with descriptions, and `help CMD`
shows the syntax for one command.
Start with `tea -q` to suppress the banner; the browser edition offers
the same editing and completion.

# Your first `tea` session

Let’s load a small panel dataset, look at it, and run a regression. Save
the following as `quickstart.do`:

    * quickstart.do
    import delimited "tests/WEO.csv", clear
    rename INDICATOR_ID indicator_id
    keep if indicator_id == "NGDP_RPCH"
    rename COUNTRY_ID country_id
    keep country_id v*
    reshape long v, i(country_id) j(year)
    rename v growth
    keep if !missing(growth)

    * Restrict to G7 countries for tractable output
    keep if inlist(country_id, "USA", "DEU", "GBR", "FRA", "ITA", "JPN", "CAN")

    * Convert string country codes to numeric so we can use factor vars
    encode country_id, gen(cid)
    xtset cid year

    summarize growth
    xtdescribe

    * Fixed-effects regression of growth on its own lag
    xtreg growth L.growth, fe

Run it:

``` bash
tea quickstart.do
```

This loads the IMF *World Economic Outlook* CSV (shipped with the
distribution), pivots it from wide to long, restricts to G7 countries,
sets up the panel structure with `xtset`, and runs a fixed-effects
regression. The output is laid out like Stata’s; if you’ve used Stata
before, it should look familiar.

A few things to notice:

- `rename`, `keep if`, `reshape long` follow Stata's syntax.

- `encode` maps string country IDs to consecutive integers 1, 2, 3,
  $\ldots$ and attaches a value label so `list cid` still shows “USA”,
  “DEU”, etc.

- `xtset cid year` declares the panel structure. After this, `L.growth`
  means “growth lagged one year, gap-aware within country.”

- `xtreg ..., fe` runs fixed effects (within transformation), with
  classical SEs by default. Add `vce(robust)` for HC1 or
  `vce(cluster cid)` for clustered SEs.

# The do-file language

A do-file is a sequence of *commands*, one per line, with the following
syntax skeleton:

    [prefix:] command [varlist] [if exp] [in range] [weight] [, options]

Not every command takes every part.  A command given an `if`, an `in`, a
weight or a `by:` prefix that it does not act on stops with an error; it
never runs as though the qualifier were absent.

## Comments

Four comment forms are supported:

    * Whole-line comment starting with asterisk
    // Inline comment to end of line
    /* Block comment
       spanning multiple lines */
    generate x = 1 ///
           + 2     // line continuation: combine the next line with this one

The continuation mark works on a `*` comment line as on any other: a
comment line with `///` on it takes the next line into the comment, as
in Stata.  tea prints a warning when the line taken is not itself a
comment or blank, naming it, because nothing else shows that a command
was lost.

## Macros

Local macros are referenced as “`` `name' ``” (back-tick … tick); global
macros as `$name`.  A number goes into a macro as Stata writes it, under
`%18.0g` (`local t = 1/3` is `.3333333333333333`), and `display` with no
format shows it under `%10.0g` (`display 1/3` is `.33333333`; a number
of nine digits or more is shown as `1.235e+08`, so give a format,
`display %12.0g x`, to see them all).  Stored
results (`r()`, `e()`, `_b[]`, `_se[]`) keep the full double; `return
list` and `ereturn list` show them with sixteen digits
(`r(mean) =  10.5`, `r(sd) =  5.780751285701166`).  The sum, the mean
and the variance of `summarize` are correct to the last digit of a
double.  A result that does not exist (the standard deviation of one
observation) is missing, `.`.  `_b[name]` or
`_se[name]` for a name the last estimation does not have is an error
(return code 111; 301 when nothing has been estimated).  They can be written the same way,
`` `r(mean)' `` and `` `e(cmd)' ``, and so can the extended macro
functions that read something: `` `: variable label x' ``, `` `: value
label x' ``, `` `: label lbl 2' ``, `` `: type x' ``, `` `: format x' ``,
`` `: sortedby' ``, `` `: word count ...' ``, `` `: word 2 of ...' ``,
`` `: length local m' ``, `` `: display %9.2f expr' ``, and the names
of a matrix, `` `: colnames e(b)' `` and `` `: rownames M' ``
(`colfullnames` and `rowfullnames` keep the equation, `lev:_cons`)
(also as `local name : ...` and `global name : ...`).

    local x = 5
    display "x = `x'"             // x = 5

    global path "/home/me/data"
    use "$path/employment.dta", clear

    local vars "gdp pop unemp"
    foreach v of local vars {
        summarize `v'
    }

After most estimation commands, results are stored in the `e()`
namespace:

    regress y x1 x2
    display e(N)         // sample size
    display e(r2)        // R-squared
    display _b[x1]       // x1's coefficient
    display _se[x1]      // x1's standard error

Summarize stores results in `r()`:

    summarize gdp
    display r(mean)
    display r(sd)

Of Stata's `c()` values tea has these:

| | |
|---|---|
| `c(N)`, `c(k)` | observations and variables in memory |
| `c(pi)` | |
| `c(current_date)` | `10 Dec 2026`; before the 10th the day has a blank in front, ` 5 Dec 2026`, as in Stata |
| `c(current_time)` | `14:03:22`, local time |
| `c(pwd)` | the working directory |
| `c(os)` | `Unix`, `MacOSX` or `Windows`; the browser build says `Unix` |
| `c(dirsep)` | `/` |
| `c(tea_version)` | the version of tea that is running; not in Stata |

They work in expressions (`display c(current_date)`) and as macros
(“`` `c(pwd)' ``”).  Any other name is an error (code 198), in either
form.  Stata expands an undefined “`` `c(name)' ``” to nothing and goes
on; tea does not, because a do-file that reads “`` `c(username)' ``”
would otherwise run to the end with an empty string in its place.

## Do-files that run do-files: `do`, `args`

    do prepare                        // prepare.do
    do plots.do lgdp trend "Figure 1"

A do-file has locals of its own, as in Stata: it does not see the
locals of the do-file that ran it, and it leaves none behind.  (Until
v1.6.104 the two shared one set.)  Globals and scalars are shared.
What follows the file name is handed over: `` `1' ``, `` `2' ``, ...
are the arguments, one for each word or for each text in double
quotes, and `` `0' `` is all of them as typed.

    args y trend title                // in plots.do: local y is `1', trend is `2' ...

`args` gives the arguments names.  A name without an argument is an
empty macro.  `#delimit ;` works in a block (`foreach`, `while`, `if`)
as it does outside one, and a statement written over several lines
under it is read as one line.  The results an estimation command
leaves in `e()` are there for the do-file that ran the do-file it was
in.

## Control flow

    * Conditional
    if `n' > 100 {
        display "large sample"
    }
    else {
        display "small sample"
    }

    * Foreach over a list, varlist, or numlist
    foreach v of varlist gdp pop unemp {
        quietly summarize `v'
        display "`v': N = " r(N) ", mean = " r(mean)
    }

    * Forvalues
    forvalues i = 1/5 {
        display "iteration `i'"
    }

    * While: the condition is evaluated before every pass
    local i = 0
    while `i' < 5 {
        local ++i
    }

**The values of a variable, to loop over.**  `levelsof` lists the
distinct values of a variable in order and leaves them in `r(levels)`
(their number in `r(r)`), or in a local macro:

    levelsof country, local(cs)
    foreach c of local cs {
        summarize gdp if country == "`c'"
    }

Strings come in compound quotes, so that a value with a blank in it
stays one item; `clean` leaves the quotes off, `separate(,)` changes
what stands between the values, and `missing` includes the missing
value.  `if` and `in` are taken.

**Stored matrices.**  Some results are matrices: the coefficients and
their covariance matrix after any estimation (`e(b)`, `e(V)`), the
table of `vargranger` (`r(gstats)`), `e(Sigma)` of `var`, the vectors
of `vecrank` (`e(trace)`, `e(max)`, `e(lambda)`, ...).  `matrix` copies one under a name,
and an element is read as `NAME[i,j]`:

    regress y x1 x2
    matrix b = e(b)
    matrix list b
    display b[1,2]
    local k = colsof(b)
    forvalues j = 1/`k' {
        display b[1,`j']
    }

`matrix A = (1, 2 \ 3, 4)` makes one from numbers; `matrix dir` lists
them and `matrix drop NAME` or `matrix drop _all` removes them.
`rowsof(NAME)` and `colsof(NAME)` give the size.  A matrix can be
multiplied or divided by a number (`matrix C = e(count) / 4`,
`matrix D = 2 * C`).  That is all of it: tea has no other matrix
expressions (no products of matrices, no inverses), and the
subscripts are whole numbers once their macros are expanded.  A
subscript past the size of the matrix is an error (503); Stata gives a
missing value there and goes on, which is one of the few places tea is
stricter on purpose.

**A macro character as itself.**  `` \` `` and `\$` are the backtick and
the dollar sign, with no macro looked up: how a do-file writes a line
with a macro in it into another file.

`ds` lists variable names and leaves them in `r(varlist)`; `ds,
has(type string)` and `ds, not(type string)` choose by type.

`tempvar touse` puts a variable name that is not in use into the local
macro `touse`; a variable generated under it is dropped when the
do-file ends.

`exit` (or `quit`) typed at the prompt leaves tea; in the desktop GUI it
closes the window.  In a do-file it ends that do-file, and whoever ran
the do-file goes on: the prompt, or the do-file that called it.  Inside
a loop (`foreach`, `forvalues`, `while`) it ends the loop, and every
loop that one is inside, and the line after the outermost loop runs;
that is Stata's behavior, and it makes `exit` the way out of a
`while 1 {`.  `exit 7` ends the do-file (or the
loop) with return code 7; `exit, STATA` leaves tea from anywhere.  A
brace inside a quoted string is text and does not open or close a
block.

## Capture and quietly

`quietly` suppresses output; `capture` additionally suppresses errors
(storing the return code in `_rc`):

    quietly regress y x       // runs, no output
    display _b[x]              // coefficient is still available

    capture confirm variable z // doesn't error if z doesn't exist
    if _rc != 0 {
        display "z is missing"
    }

## The `by:` prefix

    sort country year                // required before by:
    by country: generate dy = y - y[_n-1]

    bysort country (year): generate y_first = y[1]   // sorts first

`tea` enforces the sort requirement — using `by:` on unsorted data is a
hard error, not a silent miscomputation. Use `bysort` when you want it
to sort automatically.

# Data management

## Importing data

`tea` reads CSV, TSV, Stata `.dta`, Excel `.xlsx`, and OpenDocument
`.ods` files, plus its own native `.tea` binary format.  As of v1.6.7
the native format (TEA2) carries value-label sets with the dataset,
exactly like `.dta`; legacy TEA1 files still read, minus value-label
attachments.  `use`, `save`, and `merge ... using` all default a
missing extension to `.dta`.

A column of a text file is numeric when every cell that is not empty is
a number or a period by itself (a missing value), and a string
otherwise, in which case every cell is kept as it stands in the file: codes `001`, `002`, `A01` stay `001`, `002`,
`A01`.  In a workbook a cell typed as text makes its column a string
even when it looks like a number.  A row with more fields than the
header gets extra variables (`v5`, `v6`, ...).

    import delimited "data.csv", clear      // CSV
    import delimited "data.tsv", clear      // TSV (auto-detected)
    import excel "data.xlsx", firstrow clear
    import excel "data.xlsx", sheet("Sheet2") firstrow clear
    import excel "WPP2024.xlsx", sheet("Estimates") ///
        cellrange(A17:AF22000) firstrow case(lower) clear

Excel import is NATIVE: tea reads .xlsx itself (including cached
formula values and multi-sheet workbooks) with no external converter —
identically on Linux, macOS, and in the browser, where a dragged-in
workbook imports directly.  Only .ods still uses ssconvert/libreoffice.
A cell that holds an error of the workbook (`#N/A`, `#DIV/0!`) is a
missing value, and its column stays numeric.

`cellrange(A17[:AF22000])` restricts an Excel import to a sheet
rectangle — real workbooks (the UN WPP file) carry title junk above the
table, and with `firstrow` the range's FIRST row is the header row.
The end corner is optional.  `case(preserve|lower|upper)` folds the
resulting names (default preserve for Excel, lower for delimited, as in
Stata); the quoted form `case("lower")` is accepted.  For text files
the same rectangle restriction is `rowrange(r1[:r2])` and
`colrange(c1[:c2])` on `import delimited`.  Slicing is CSV-aware:
quoted cells containing commas, doubled quotes, or embedded newlines
count as single fields.

    use "data.dta", clear                   // Stata format
    use "data.tea", clear                   // native tea format

`tea` auto-detects the delimiter for `.csv` and `.tsv`; if the file
extension is ambiguous, pass `delimiter(",")` or `delimiter(tab)`
explicitly.

The `firstrow` option (for Excel) tells `tea` to use the first row as
variable names; invalid characters are removed (`Country Code` →
`CountryCode`) and a header that is empty, a duplicate, or starts with a
digit (`1960`) falls back to the Excel column letter (`F`, `BQ`, ...) —
following Stata's rule.  Without `firstrow`, columns are named `A`, `B`,
... and row 1 is kept as a data row, again as in Stata; columns mixing a
text header with numeric data become string columns.

`delimiter(tab)` or `delimiter(";")` names the separator;
`varnames(nonames)` says that the first row is data (the variables are
then `v1`, `v2`, ...); `stringcols(_all)` reads every column as text.

`import delimited` follows Stata's naming rule for CSV/TSV headers:
names are lowercased and invalid characters removed (`Country Code` →
`countrycode`); a header that is empty, a duplicate, or starts with a
digit becomes the position name `v#`.  Use `case(preserve)` (or
`case(upper)`) to override the case folding.

CSV import handles RFC 4180–style quoted fields, including embedded
commas and newlines.

## Typing data in: `input`

    input str8 name age float w
    alice  30 1.5
    "bob b" 41 .
    carol  .  2.25
    end

The rows after `input` are data, up to a line that says `end`.  A type
(`byte int long float double`, `str` or `str#`) goes with the variable
after it; a variable with none is a number.  Values are separated by
blanks or commas, a string with a blank in it goes in double quotes,
and `.` is missing.

- With no data in memory the variables are made.
- With data in memory and new variable names, the variables are added
  beside the rows there are: `input` reads one row for each of them and
  then ends by itself, and no `end` is written (as in Stata, where an
  `end` there is an error).
- `input` with no names adds rows below, a value for every variable.

A faulty `input` line is an error where it stands, and the rows after
it are then not read as data.  A row with too few or too many values,
or a word where a number belongs, is an error at `end`, and nothing is
changed.  `input` stands at the top level of a do-file or at the
prompt, not inside a loop or block.

## Saving data

    save "out.dta", replace            // Stata format (default for .dta)
    save "out.tea", replace            // native tea format
    export delimited "out.csv", replace
    export delimited "out.tsv", replace
    export excel x y using "out.xlsx" if year > 2000, firstrow(variables) replace

**Format choice.** Use `.dta` if the data will be read by Stata. Use
`.tea` if it’s a temporary file between `tea` sessions (faster to
read/write, no readstat overhead). Use `.csv` or `.tsv` if a
non-statistical tool will consume the data.  `export excel` writes the
`.xlsx` format; under a name ending in `.xls` it writes that format too
and says so, since tea has no writer for the old binary one.

## Generating and modifying variables

    generate gdp_log = log(gdp)
    generate growth = (gdp - gdp[_n-1]) / gdp[_n-1]
    replace growth = . if year == 1990             // missing for first year

    generate str8 region = "WEST"
    replace region = "EAST" if country_id == "CHN"

The `str#` prefix declares a string variable (the number is the maximum
width, used by Stata when writing `.dta` files; in `tea` it’s cosmetic
on read but compressed back on write).

Numbers and strings do not mix.  A string where a number is needed, or
a number where a string is, stops the command with "type mismatch"
(code 109) before any data are touched:

    keep if code > 0             // code is a string: error, not "keep all"
    generate k = strlen(year)    // year is a number: error
    replace x = "a"              // x is a number: error

Convert first, with `real()`, `string()`, `destring` or `tostring`.  The
one mixed operation is duplication: `"ab" * 3` is `ababab`.

What the two commands print is what Stata prints: `generate` nothing,
or `(n missing values generated)`; `replace` the number of values that
are no longer what they were, `(n real changes made)`, and how many of
them became missing.  A value replaced by itself is no change.  (Until
v1.6.104 both printed tea's own `(n values changed)`.)

A condition holds when it is not 0, and a missing value is not 0.  So
`keep if x` keeps the rows where `x` is missing, `. & 1` is 1, `!.` is
0, and `cond(x, a, b)` gives `a` for a missing `x` (a fourth argument,
if given, is what a missing `x` returns).  This is Stata's rule, and
one of its footguns: write `keep if x == 1`, or `x != 0 & !missing(x)`,
when missing should not pass.

Macros and string literals can be of any length.  A command can be
4,095 characters long after the command word, and its list of
variables, its `if` condition and its options 2,047 each; a longer one
is an error, never a silently shortened command.

## `egen` extended generators

`egen` provides aggregate functions that `generate` can’t do in a single
expression:

    egen mean_gdp     = mean(gdp), by(country)
    egen total_pop    = total(pop)
    egen rank_gdp     = rank(gdp)
    egen group_id     = group(country region)         // assigns 1..K
    egen row_total    = rowtotal(x1 x2 x3 x4)
    egen has_any      = anyvalue(x), values(1 5 9)

`duplicates tag id year, generate(dup)` counts, for each row, the other
rows with the same values; `duplicates drop id year, force` drops them
(`force` is required with a list of variables, as in Stata).

The full list of functions: `mean`, `sum`, `total`, `count`, `min`,
`max`, `sd`, `var`, `median`, `group`, `rank`, `rowtotal`, `rowmean`,
`rowmin`, `rowmax`, `rowmiss`, `rownonmiss`, `tag`, `seq`, `anyvalue`,
`concat`.

## Type conversion

    * Numeric -> string
    tostring year, generate(year_str)

    * String -> numeric (errors if non-numeric values present)
    destring score, generate(score_n)
    destring score, generate(score_n) force      // converts non-numeric to .

    * String -> integer codes + value label
    encode country_id, generate(cid)             // alphabetical 1..K

    * Integer codes -> string (inverse of encode)
    decode cid, generate(country_str)

    * Recoding numeric values
    recode age (0/17 = 1 "minor") (18/64 = 2 "working") (65/max = 3 "senior"), gen(age_cat)

## Labels

    label data "World Economic Outlook subset"
    label variable growth "Real GDP growth (%)"

    label define region 1 "North" 2 "South" 3 "East" 4 "West"
    label values region region
    label define region 5 "Centre", add          // add to a set that exists
    label define region 1 "N", modify            // change one of its texts
    label define region 1 "Up" 2 "Down", replace // start the set afresh

A set that exists cannot be defined again without `add`, `modify` or
`replace` (code 110), as in Stata.

    format gdp pop* %12.2f                       // or: format %12.2f gdp pop*
    format date %td

`format` sets how the variables of a list are displayed; the format is
the word that begins with `%`, last or first.

# Exploring data

## `status`

A one-line summary of what's in memory — a tea extension (Stata has no
single equivalent):

    . status
    WB_final.dta — 25,808,384 obs, 7 vars, 1.9 GB  (sorted: CountryCode year; xtset: ifscode year)

The source name is tracked through `use` / `import` / `sysuse`, updated
by `save`, and cleared by `clear`.
The memory figure is the exact in-memory data size: 8 bytes per numeric
cell, pointer plus string length per string cell.

## Progress indicator

Long operations (import, reshape, merge) show a live progress line —
another tea extension, useful because tea runs on one CPU and big jobs
can otherwise look hung:

    reshape long: 42% (10,800,000/25,808,384)

External conversion work of unknown length — the ssconvert/libreoffice
phase of `import excel`, which dominates on big workbooks — shows an
activity form instead, a spinner with elapsed time:

    converting WB_data.xlsx / 34s

Do-file execution is quiet by default; `set echo on` prints each line
Stata-style (`. <line>`) before its output — real Stata echoes `do` by
default, a documented tea deviation in favor of stable batch output.
The browser editor's Run button uses it, so the web terminal shows
commands with their results.

Long interactive output can be paged, in the manner of Stata's `more`: after
`set more on`, `list` and `describe` pause at each screenful with
`--more--` (any key = next page, Enter = one line, q = stop).  Only the
interactive REPL with a terminal ever pages; do-files, pipes, and logs
always stream.  Default is off, as in modern Stata.

It is deliberately invisible everywhere it could interfere: nothing is
drawn until an operation has run for about a second (short operations
produce zero output), it goes to stderr only when stderr is a terminal
(logs, pipes, batch runs, and `capture` never see it), and the line is
erased on completion so nothing lands in scrollback.  `set progress off`
disables it entirely.

## `describe`

    describe                          // all variables
    describe gdp pop                  // just these two
    describe gdp*                     // wildcards work
    describe, short                   // the numbers of rows and of variables only

Shows variable name, storage type, display format, and variable label.

## `list`

    list                              // all rows (capped at 200)
    list in 1/10                      // first 10 rows
    list in -5/l                      // last 5 rows
    list country year gdp if year == 2020

In an `in` range `f` is the first row and `l` the last, and a negative
number counts from the end: `in -5/l` is the last five rows, `in f/-2`
all but the last.  This holds for every command that takes `in`.

A range that is not within the data is an error, as in Stata
(`observation numbers out of range`, code 198): `in 250/260` on 200
rows, `in 190/260`, `in 0/5`, `in 10/5`.  The command does not run.

Column widths auto-fit to the maximum of header and value widths.

## `summarize`

    summarize                         // all numeric variables
    summarize gdp, detail             // adds percentiles, skewness, kurtosis
    summarize gdp if year >= 2000
    bysort country: summarize gdp

After `summarize`, the following `r()` macros are set: `r(N)`,
`r(mean)`, `r(sd)`, `r(min)`, `r(max)`, `r(sum)`, `r(Var)`. With
`detail`, also `r(p1)`, `r(p5)`, `r(p10)`, `r(p25)`, `r(p50)`, `r(p75)`,
`r(p90)`, `r(p95)`, `r(p99)`, `r(skewness)`, `r(kurtosis)`.

## `tabulate`

    tabulate region                                 // one-way: frequency, percent, cumulative
    tabulate region, missing sort                   // missing as a category; most frequent first
    tabulate region, generate(reg_)                 // indicators reg_1, reg_2, ...
    tabulate region urban                           // two-way table of counts
    tabulate region urban, chi2 lrchi2 V            // tests of independence, Cramer's V
    tabulate region urban, row column cell nofreq   // percentages
    tab1 region urban year                          // a one-way table of each

Values are ordered as numbers (1, 2, 10) or as strings, and missing
values are left out unless `missing` is given.  `tabulate` takes one or
two variables; a third is an error, not a variable that is quietly
dropped.  Stored: `r(N)`, `r(r)`, and for two variables `r(c)`,
`r(chi2)`, `r(p)`, `r(chi2_lr)`, `r(p_lr)`, `r(CramersV)`.  fweights are
counts; aweights are scaled to add up to the number of observations.

## `correlate` and `pwcorr`

    correlate v1 v2 v3 [, means covariance]
    pwcorr v1 v2 v3 [if] [in] [, sig obs star(#) print(#)]

`correlate` uses listwise deletion (one common sample for the whole
matrix, Stata's behavior); `pwcorr` computes each pair on its own
maximal sample.  `means` prefixes the summary block; `covariance`
prints the covariance matrix instead.

## `ttest`

    ttest v == 3            // one-sample
    ttest v1 == v2          // paired
    ttest v, by(group)      // two-sample (pooled; add unequal for Welch)

The footer states the null hypothesis, the t statistic and its degrees
of freedom, and the p-value against each of the three alternatives.

## `codebook`

    codebook                          // all variables
    codebook gdp                      // just one

Reports type, unique values, missing count, range, and distribution
summary. More compact than `summarize, detail` for screening a new
dataset.

## `count`

    count                             // total observations
    count if missing(gdp)
    count if gdp > 0 & year >= 2000

After `count`, `r(N)` holds the count.

# Reshaping, merging, aggregating

## `sort` and `gsort`

    sort country year                 // ascending on both
    gsort -gdp                        // descending on gdp
    gsort country -year               // mixed

## `reshape`

`reshape` is in-place — to keep the original you must `frame copy`
(or `preserve`) first.

    * Wide to long: each yY variable becomes y at year Y
    reshape long y, i(country) j(year)

    * Long to wide
    reshape wide y, i(country) j(year)

    * Multiple stubs
    reshape long y z, i(country) j(year)

    * String j: levels are name suffixes (long) or column-name parts (wide)
    reshape wide y, i(country year) j(indicator_code) string
    reshape long y, i(country year) j(indicator_code) string

Variables that are not part of a stub and not in `i()` are **carried
along**, as in Stata: going long they are replicated across the
j-rows of each wide observation; going wide they must be constant within
each `i()` group (error r(9) otherwise — drop them or add them to `i()`).
Formats and variable labels survive on `i()` and carried columns.

Going wide, every generated column name (`stub` + j value) must be a
valid identifier; if your j values contain characters like `.`, clean
them first with `strtoname()`:

    gen code_safe = strtoname(indicator_code)
    reshape wide y, i(country year) j(code_safe) string

`reshape wide` also insists that j is never missing/empty and never
repeats within an `i()` group — both are data errors in Stata, and tea
fails loudly rather than guessing.

## `preserve` / `restore`

`preserve` snapshots the data in memory; `restore` brings the snapshot
back.  One level deep, as in Stata.  The snapshot lives on disk as a
native `.tea` tempfile, so preserving a large dataset does not double
peak memory.

    preserve
    keep indicator_code indicator_name
    duplicates drop
    save "lookup.dta", replace
    restore

Variants: `restore, not` discards the snapshot without reloading;
`restore, preserve` reloads but keeps the snapshot for another
`restore`.  A preserve still pending when a do-file concludes —
normally or via an abort — is restored automatically, with a note
(Stata behavior).

## `merge`

    merge 1:1 country year using "macro.dta"
    merge m:1 country     using "country_attrs.dta"
    merge 1:m country year using "panel_history.dta"

After `merge`, the variable `_merge` encodes the match status: 1 =
master only, 2 = using only, 3 = matched.

    merge m:1 country using attrs, keep(match master) keepusing(region) nogenerate
    merge 1:1 country year using revised, update            // fill the master's missing values
    merge 1:1 country year using revised, update replace    // and take the using value in a conflict
    merge m:1 country using attrs, assert(match)            // stop unless every row matched

- A `1` in `1:1`, `m:1` or `1:m` is checked: if the keys do not identify
  the rows on that side, `merge` stops with return code 459 and the data
  are untouched.
- `_merge` must not exist already (return code 110): drop it, or use
  `generate(name)` or `nogenerate`.
- With `update`, a matched row is 3 when nothing changed, 4 when a
  missing value of the master was filled from the using data, and 5 when
  the two disagree on a nonmissing value (the master's value stays
  unless `replace` is given).
- `assert()` that fails returns 9 and leaves the merged data, `_merge`
  included, in memory to be looked at.

`m:m` is deliberately rejected. If you think you need `m:m`, you almost
certainly want a different operation (`joinby`-style cross product, or
an explicit deduplication before merging).

## `joinby`: every pair of rows with the same key

    joinby id using other.dta                       // each row of id in memory with each in the file
    joinby id using other.dta, unmatched(both)      // and the rows without a partner
    joinby using other.dta, unmatched(master) _merge(m)

Where `merge` needs the key to be unique on one side, `joinby` forms
every combination: three rows of `id` 1 in memory and two in the file
give six rows.  Without a list of variables the key is the variables
the two datasets have in common.  Rows without a partner are dropped
unless `unmatched()` keeps them: `master`, `using` or `both`; then
`_merge` (or the variable `_merge()` names) is 1 for a row that was
only in memory, 2 for one only in the file, 3 for a pair.  A variable
that is in both datasets and not in the key keeps the value it has in
memory.  The result is sorted by the key.  `update` and `replace` are
not there.

## `cross`: every row with every row

    cross using other.dta

Every row of the data in memory with every row of the file: three rows
and two give six.  The rows of the data run through within each row of
the file (20, 30, 40 with `male`, then 20, 30, 40 with `female`).  A
variable that is in both keeps the values it has in memory.  `joinby`
does the same within the groups of a key.

## `stack`: variables one under the other

    stack a b c d, into(e f) clear          // a over c in e, b over d in f
    stack a b a c, into(a bc) clear         // a variable may be named twice
    stack a b a c, group(2) clear           // the same, named after the first group
    stack a b c d, into(e f) clear wide     // and a, b, c, d kept
    stack a b c d, into(e f)                // clear may be left out

The variables of the list are taken in groups of as many as `into()`
names (or in `group(#)` groups of equal size, the new variables then
named after the first group), and the groups are put one under the
other.  `_stack` is 1 in the rows of the first group, 2 in those of the
second, and so on; with $N$ rows and $G$ groups the result has $N
\times G$.  Only `_stack` and the new variables remain; `wide` keeps
the variables of the list that are not among the new ones, each with
its values in the rows of its own group and missing in the others.
`if` and `in` choose the rows that are stacked.  The data in memory are
replaced; `clear` says so and is not required (Stata asks first when
the command is typed, and in a do-file run in batch goes ahead without
it).  The number of variables must be
a multiple of the number of new ones, and a string cannot be stacked on
a number.

## `xpose`: rows into columns

    xpose, clear                 // observations become variables v1, v2, ...
    xpose, clear varname         // and _varname holds the names the variables had
    xpose, clear format(%9.2f)

Observations become variables and variables observations.  The new
variables are `v1`, `v2`, ...; a string variable becomes a row of
missing values.  `varname` adds the string variable `_varname` with the
old names, and when the data to be transposed have a string variable
`_varname`, its values name the new variables (and it is not itself a
row), so that `xpose` twice gives the data back.  `format` gives the
new variables the widest numeric format of the old ones, `format(%fmt)`
the one named.  `promote` is accepted and changes nothing: tea keeps
every number in full, and so does Stata in every case tried: its new
variables came out `double` with or without `promote` (run 45), though
its manual names the default storage type.  `clear` is required.

## `append`

    append using FILE [FILE ...] [, generate(newvar) keep(varlist) force]

The rows of each file go below the data in memory.  Variables are
matched by name: one that only a file has is added, with missing values
above; one that only the data in memory have is missing below.

    use survey2024, clear
    append using survey2025 survey2026, generate(wave)

`generate(newvar)` marks where each row came from: 0 for the data in
memory, 1 for the first file, 2 for the second.  `keep(varlist)` takes
only those variables from the files.  A variable that is a string on
one side and a number on the other is an error; with `force` the file
is appended and its values of that variable are left missing.  Every
file is read and checked before anything in memory changes.

## `collapse`

    collapse (mean) gdp pop (sum) revenue (sd) sd_gdp = gdp, by(country)
    collapse (median) gdp [aweight=pop], by(region year)

Available aggregators: `mean`, `median`, `sum`, `min`, `max`, `sd`,
`count`, `first`, `last`, `p25`, `p50`, `p75`, `p10`, `p90`.

## Adding rows: `expand`, `fillin`, `tsfill`

    expand 2                          // every row twice
    expand n if n > 1, generate(copy) // n copies of a row; copy is 1 on the new ones
    fillin country year               // a row for every country-year pair
    tsfill                            // a row for every year the data skip
    tsfill, full                      // every panel from the first year of any to the last

`expand` makes each row into as many copies as the expression says,
rounded to the nearest whole number; the copies are added below the
data, those of the first row first.  A count below 1, or missing,
leaves the row as it is.  `generate()` makes a variable that is 0 on
the rows that were there and 1 on the copies.

`fillin` adds a row for every combination of the values of its
variables that the data do not have.  The other variables are missing
on those rows, `_fillin` is 1 there and 0 elsewhere, and the data are
left sorted by the variables.

`tsfill` works on data declared with `tsset` or `xtset`: it adds a row
for every time between the first and the last that is not there, with
the other variables missing.  In a panel each unit is filled between
its own first and last time; `full` fills every unit from the first
time of any to the last.  Lags and differences then mean one period,
not one row.

## Quantile groups: `xtile`

    xtile q = income, nquantiles(5)           // quintile of income: 1 to 5
    xtile q = income [fweight=n], nq(4)
    xtile g = age, cutpoints(cut)             // groups at the values of cut

The new variable is 1 where the expression is at or below the first
cut point, 2 above it and at or below the second, and so on; it is
missing where the expression is.  The cut points are the quantiles of
the expression on the rows of `if` and `in` (those `summarize, detail`
reports; `nquantiles(2)`, the median, is the default), or
the values of the variable `cutpoints()` names.  `altdef` is not there.

## Quantiles as data: `pctile` and `_pctile`

    pctile dec = income, nquantiles(10) genp(pc)   // the nine deciles, in rows 1 to 9
    pctile med = income                            // the median, in row 1
    _pctile income, percentiles(10 50 90)          // r(r1) r(r2) r(r3)
    _pctile income [fweight=n], nquantiles(4)      // the quartiles in r(r1) to r(r3)

`pctile` writes the quantiles of the expression into the first rows of
a new variable (`nquantiles(#)` of them less one; 2, the median, is the
default) and, with `genp()`, the percentages they stand for into
another.  `_pctile` leaves them in `r(r1)`, `r(r2)`, ...; it takes
`nquantiles()` or `percentiles()`, a list of numbers above 0 and below
100.  Both take `if`, `in` and weights, and both use the rule of
`summarize, detail`, so `_pctile x, p(50)` is `r(p50)`.  `altdef` is not
there.

## Parts of a string: `split`

    split name                                // at blanks: name1, name2, ...
    split date, parse(/) generate(d) destring // d1 d2 d3, as numbers
    split s, parse(, ";") limit(2)

The parts of the string between the parse strings become new variables
`stub1`, `stub2`, ...; the stub is the variable's name unless
`generate()` gives one, and the parse string is a blank unless
`parse()` gives others (a blank inside `parse()` is written `" "`).
The string is trimmed of blanks at its ends first, unless `notrim`.
With no `parse()`, splitting takes the words: a run of blanks is one
break, and `notrim` does not go with it.  With `parse()`, two parse
strings in a row have an empty part between them, also when the string
is a blank (`parse(" ")`); a parse string at the very end of the text
has no part after it.
`limit(#)` makes at most that many variables, and what follows the
last part made is left out.  `destring` makes a new variable numeric
when all its parts are numbers (`force`: the others become missing;
`ignore("$,")`: these characters are taken out first).  `r(nvars)` and
`r(varlist)` say what was made.

## Tables of summary statistics: `estpost`, `eststo`, `esttab`

These are commands of the `estout` package, which many do-files use for
the table of summary statistics.  tea has them as far as that table
needs them:

    eststo clear
    estpost tabstat tfr gdp lur, statistics(mean sd count) columns(statistics)
    eststo all
    estpost tabstat tfr gdp lur if group == 1, statistics(mean sd count) columns(statistics)
    eststo ae
    esttab all ae using stats.rtf, replace                  ///
        cells("mean(fmt(2)) sd(fmt(2)) count(fmt(0))")      ///
        label nonumbers collabels("Mean" "SD" "N")          ///
        mtitles("All" "Advanced")                           ///
        refcat(tfr "Demography" gdp "Economy", nolabel)     ///
        title("Table 1.  Summary statistics")

`estpost tabstat` computes the statistics and leaves each as a vector,
`e(mean)`, `e(sd)`, `e(count)`, ..., with the variables as its columns
(`n` is `e(count)`, `median` is `e(p50)`).  `eststo NAME` keeps the
current `e()` results under a name (`eststo` alone: `est1`, `est2`,
...; `eststo NAME: command` runs the command first; `eststo clear`
forgets them all).  `estadd matrix NAME = M, replace` puts a matrix
into the current results as `e(NAME)`, for instance a count rescaled
with `matrix C = e(count) / 4`.

`esttab` writes the table: a row for each variable and, for each set
of results, the columns that `cells()` names, each with its `fmt()`
(a number of decimals or a format) and, if wanted, a `label()`.  A
quoted group in `cells()` stands side by side; bare names stand below
one another.  The file's extension or an option gives the form:
tab-separated (`tab`), comma-separated (`.csv`, `csv`), fixed width
(the screen, `.txt`, `fixed`), RTF for a word processor (`.rtf`).
Options: `label`, `nonumbers`, `mtitles()`, `nomtitles`, `collabels()`,
`refcat()`, `title()`, `note()`, `addnotes()`, `noobs`, `replace`.

A variable with no observation on the rows chosen has every statistic
missing, the count too.  A model's title, unless `mtitles()` gives it,
is its dependent variable, so the title row is empty for posted
statistics.

What is not there: `esttab` without `cells()` (the table of regression
coefficients is left to `outreg2` and `estout`, by decision), LaTeX
and HTML output,
`estpost` for commands other than `tabstat`, `estadd scalar` and
`estadd local`, `by()` in `estpost tabstat`.  Each says so.  The
tab- and comma-separated tables are meant to be the package's cell for
cell; the RTF has the same cells in tea's own markup.

## Frames

A frame is a named in-memory dataset. Multiple frames let you keep
several datasets loaded at once.

    frame create macro
    frame change macro
    use "macro.dta", clear

    frame change default
    * now we're back on the original frame

    frame copy default backup    // duplicate default into a new frame
    frame drop backup

# Time series and panel data

## Declaring panel / time structure

    tsset year                        // pure time series
    xtset country year                 // panel
    tsset country year                 // the same
    xtset country year, yearly         // explicit time unit

After this, time-series operators are valid:

<div class="center">

| Operator   | Meaning                              |
|:-----------|:-------------------------------------|
| `L.x`      | first lag (one period back)          |
| `L2.x`     | second lag                           |
| `L(1/3).x` | first through third lags             |
| `F.x`      | first lead                           |
| `D.x`      | first difference                     |
| `D2.x`     | second difference (Stata’s notation) |
| `S.x`      | seasonal difference                  |

</div>

These can mix with factor variables (with one limitation; see
the "Factor variables" chapter):

    regress y L.y x i.region              // OLS with lag and region dummies
    xtreg y L(1/3).y x, fe                 // panel FE with three lags

`tea`’s time-series operators are *gap-aware*: if a country has data for
1995 but not 1996, `L.y` for 1997 returns missing (not the 1995 value).

The declaration lasts until one of its variables is dropped: through
`sort`, `drop`, `rename`, `order`, `merge`, and through `save` and `use`
(a file saved by Stata brings its `xtset` too).  `collapse` and `reshape`
make a new dataset and end it.  The panel and time-series commands, and
`predict` after them, work on the rows in panel and time order whatever
order the data are in, and leave the rows as they found them:

    sort gdp
    xtreg y x, fe           // the same estimates as before the sort
    list in 1/5             // still in order of gdp

`in` and `_n` in such a command count rows in the order you see.

`xtset` by itself shows the declaration and returns `r(panelvar)` and
`r(timevar)`.

## `xtdescribe` and `xtsum`

    xtdescribe
    xtsum gdp pop [if] [in]

`xtdescribe` reports number of panels, observations per panel
(min/avg/max), and sample pattern.  `xtsum` gives each variable's mean,
standard deviation, minimum and maximum three ways: overall, between
(the panel means) and within (deviations from the panel mean, with the
overall mean added back).

## `ipolate`

    ipolate y x, generate(y_i)             // linear interpolation of y on x
    ipolate y x, generate(y_e) epolate     // and extrapolation past the ends
    by country: ipolate y year, gen(y_i)   // within each group

Rows with the same `x` count as one point at the mean of their `y`.

# Factor variables

Stata’s factor-variable grammar lets you include categorical regressors
and their interactions inline, without manually generating dummies.
`tea` supports the same grammar across every estimator (`regress`,
`xtreg`, `logit`, `probit`, `poisson`, `ivregress`).

## Atoms

<div class="center">

| Token     | Meaning                                                |
|:----------|:-------------------------------------------------------|
| `i.var`   | dummies for each non-base level; base = smallest level |
| `ib2.var` | same, with base level explicitly set to 2              |
| `ib(last).var` | base = the largest level; also `ib(first)`, `ib(freq)` |
| `ibn.var` | no base level: a dummy for every level (use with `noconstant`) |
| `2.var`   | the dummy for one level                                |
| `c.var`   | continuous regressor (mostly for use inside `#`)       |

</div>

    regress wage exper i.region              // region dummies
    regress wage exper ib2.region            // base = region 2

The levels, and the base level, are those of the estimation sample:
after `if firm >= 3`, or when a lag has removed the first year of every
panel, the base is the smallest level that is left.  A base level's
coefficient reads as zero (`_b[1.region]`, `_b[1b.region]`).

`i.var` requires `var` to be numeric. For string identifiers (e.g. ISO
country codes), use `encode` first:

    encode country_id, gen(cid)
    regress y x i.cid

## Interactions

<div class="center">

| Token  | Meaning                                              |
|:-------|:-----------------------------------------------------|
| `A#B`  | interaction; which cells become columns depends on the rest of the model |
| `A##B` | main effects + interaction (equivalent to `A B A#B`) |

</div>

    regress wage i.region#c.exper            // region-specific slopes
    regress wage i.region##c.exper           // adds main effects of region and exper
    regress wage i.region#i.year             // region-by-year interaction

The `c.` prefix tells `tea` to treat the variable as continuous in an
interaction — without it, a numeric variable would be expanded as a
factor (`a#b` is `i.a#i.b`).

Which cells of an interaction enter the model follows Stata.  A cell in
which some of the factors sit at their base levels is left out when the
term without those factors is in the model too (the constant always is):

| Model | Columns of the interaction |
|:------|:---------------------------|
| `i.a#i.b` | every cell except the one where both are at base |
| `i.a i.a#i.b` | for each level of `a`, the non-base levels of `b` |
| `i.a##i.b` | the cells where neither is at base |
| `i.a#c.x` | a slope for every level of `a` |
| `i.a#c.x x`, `i.a##c.x` | a slope for every non-base level of `a` |

When regressors are collinear one of them is omitted, and the constant
is kept in preference to any of them.  Which one follows Stata, which
has two habits.  `xtreg`, `areg`, `ivregress`, `logit`, `probit` and
`poisson` omit the later variable in the list (`ivregress` takes the
endogenous variables first).  `regress` does not look at the order.  It
takes the variables largest first: at each step the one with the most
variation left after those already taken, and a variable with nothing
left is omitted.  Of `x`, `2*x` and `z` it omits `x`.  Of `x`, `z` and
`x + z` the sum goes in first, and what is then left of `x` equals what
is left of `z` exactly; which of the two is omitted is decided by the
last digits of a floating-point sum.  It is the same variable in every
order of the list, and tea's arithmetic is arranged to give the one
Stata gives (it does in all but one of the cases compared; see
`COMPATIBILITY.md`), but there is no reason behind the choice and a
do-file should not depend on it.  With weights the variation is the
weighted one.  The fit, the residuals and the predictions
are the same whichever variable goes.  Neither habit is documented by
Stata; both are what its output shows (see `COMPATIBILITY.md`).

## Coefficient naming

Factor expansions produce coefficients with structured names that
`predict`, `margins`, and `_b[]` all understand:

    regress wage i.region
    display _b[2.region]                      // coefficient on region 2 dummy
    display _b[3.region#c.exper]              // interaction coefficient
    test 2.region 3.region                    // joint test of two levels
    testparm i.region                         // every level of region
    testparm i.region#c.exper                 // every slope of the interaction

## Known limitation: factor × TS-op composition

Tokens like `i.country#c.L.gdp` (factor interaction with a lagged
regressor) are **not** supported.

**Workaround:** pre-compute the lag manually and use the bare variable
inside the interaction:

    generate L1_gdp = L.gdp
    regress y i.country#c.L1_gdp                // works

# Linear regression

## Basic syntax

    regress y x1 x2 x3
    regress y x1 x2, vce(robust)               // HC1 robust SEs
    regress y x1 x2, vce(cluster country)      // CR1 clustered SEs
    regress y x1 x2 [fweight=n], vce(robust)   // frequency weights

Weight types: `fweight` (frequency, integer), `aweight` (analytic,
rescaled to sum to $N$), `pweight` (probability, no rescaling),
`iweight` (importance, like `aweight` but no rescaling).

## Output

A standard ANOVA table with $F$-statistic and $R^2$, followed by the
coefficient table with $t$-statistics, $p$-values, and 95% confidence
intervals. After `regress`, the following are stored:

- `e(N)`, `e(r2)`, `e(r2_a)`, `e(rmse)`, `e(F)`, `e(p)`, `e(df_r)`,
  `e(df_m)`

- `_b[varname]` and `_se[varname]` for each coefficient, plus
  `_b[_cons]` and `_se[_cons]`.

## Robust and clustered SEs

The implementation uses HC1 for robust and CR1 for clustered, matching
Stata’s defaults. Cluster variables may be string (panel IDs) or
numeric.

With clustered standard errors the t tests, confidence intervals, the
model F, `test` and `lincom` use (number of clusters $-$ 1) degrees of
freedom, and `e(df_r)` is that number; `e(rmse)` keeps $N-K$.  The same
holds for `xtreg, fe` with `vce(robust)` (which clusters on the panel)
or `vce(cluster)`, and for `areg` with `vce(cluster)`.

## Constraints and hypothesis tests

After `regress`, use `test` for joint hypotheses and `lincom` for linear
combinations:

    regress y x1 x2 x3 x4

    test x1 = x2                                  // single restriction
    test x1 = 0, x2 = 0                           // joint (F-test)
    test x1 x2 x3                                 // all = 0 jointly

    testparm x1 x2 i.region                       // all = 0 jointly; i.region = every level

    lincom x1 + x2                                 // linear combination + CI
    lincom 0.5*x1 + 0.5*x2 - x3

# Panel regression

## Fixed effects

    xtset country year
    xtreg y x1 x2, fe                              // within
    xtreg y x1 x2                                  // no option: random effects, as in Stata
    xtreg y x1 x2, fe vce(cluster country)

Output includes:

- Within / between / overall $R^2$

- $\sigma_u$, $\sigma_e$, $\rho$ (variance components)

- $F$-test of $u_i = 0$

- `corr(u_i, Xb)` — informally measures the FE–RE departure

Identifies as `e(cmd) = "xtreg"` with `e(model) = "fe"`.

## Random effects

    xtreg y x1 x2, re                              // Swamy-Arora FGLS

Implementation: Swamy-Arora variant (the Stata default). Two-step FGLS —
first estimate $\sigma_u^2$, $\sigma_e^2$ from the within and between
residuals; then quasi-demean using
$\theta = 1 - \sigma_e / \sqrt{T \sigma_u^2 + \sigma_e^2}$.

## Between effects

    xtreg y x1 x2, be                              // OLS on panel means

Collapses the data to one observation per panel (the panel means of $y$
and each $x$), then runs OLS. This is the BE estimator that underpins
one of the components of the RE-FE decomposition.

## Hausman test

    quietly xtreg y x1 x2, fe                      // populates fe_est
    quietly xtreg y x1 x2, re                      // populates re_est
    hausman                                         // tests FE vs RE

Order of `xtreg fe` and `xtreg re` doesn’t matter; `tea` keeps both in
dedicated workspace slots and the `hausman` command (no arguments
needed) tests their coefficient difference.

## `areg`: absorbed fixed effects

    areg y x1 x2, absorb(groupvar) [robust cluster(v)]

The within transform on `absorb()` groups: coefficients are identical
to including a full set of group indicators (verified in the test
suite to every printed digit, standard errors included), but the
indicators are never materialized.  Degrees of freedom are the
dummy-equivalent `N - K - G`, so classical, robust, and clustered
standard errors all match the dummy regression's.  `_cons` is reported
as `xtreg, fe` reports it: the intercept at which the absorbed effects
average zero over the sample.  Stored: `e(N)`, `e(r2)`, `e(r2_a)`,
`e(rmse)`, `e(rss)`, `e(tss)`, `e(df_m)`, `e(df_r)`, `e(df_a)`.

## `xtivreg`: panel instrumental variables

    xtivreg y [exog] (endog = instruments) [, re ec2sls nosa vce(robust) small]
    xtivreg y [exog] (endog = instruments), fe [vce(robust) small]

Two estimators: random effects, which is the default as in Stata, and
fixed effects.  The table lists the endogenous regressors first, then
the exogenous ones, then the constant, and `e(b)` is in that order.
Both report `z` statistics; `test` after either gives a chi-squared.

**Random effects** (`re`, or no option).  The variance components come
from two auxiliary fits: `sigma_e` from the residuals of the within
2SLS regression, `sigma_u` from those of the between 2SLS regression
(on the panel means, one row a panel, the squares weighted by the
panel lengths).  The default is the Swamy-Arora estimator with its
degrees-of-freedom corrections; `nosa` gives the Baltagi-Chang
estimators without them.  (The divisor of $\sigma_e^2$ is $N - n - K
+ 1$, $K$ counting every regressor and the constant, when the panels
differ in length; on a balanced panel it is $N - n$ less the
regressors that vary within the panels.  The two differ only when a
regressor does not vary within the panels.  This is what Stata's
numbers show; whether the balance is what decides is still being
checked.)  Each variable then has $\theta_i$ times its
panel mean taken out, $\theta_i = 1 - \sqrt{\sigma_e^2/(T_i\sigma_u^2 +
\sigma_e^2)}$, and 2SLS is run on the transformed equation:

- G2SLS (Balestra and Varadharajan-Krishnakumar), the default: the
  instruments are transformed the same way;
- EC2SLS (Baltagi), with `ec2sls`: the instruments are the
  within-transformed ones (each with its overall mean put back), their
  panel means, and the transformed constant.

A regressor or an instrument that does not vary within the panels is
allowed.  The header gives the three R-squared (squared correlations
of the prediction with the outcome: within, between and overall) and
the Wald test of the slopes.  Stored: `e(N)`, `e(N_g)`, `e(g_min)`,
`e(g_avg)`, `e(g_max)`, `e(sigma_u)`, `e(sigma_e)`, `e(sigma)`,
`e(rho)`, `e(r2_w)`, `e(r2_b)`, `e(r2_o)`, `e(chi2)`, `e(df_m)`,
`e(m_p)`, `e(rank)`, `e(df_rz)`, `e(N_clust)`, `e(Tcon)`, `e(vce)`,
and `e(model)` (`g2sls` or `ec2sls`); `e(theta)` when the panels are
balanced, and `e(thta_min)`, `e(thta_5)`, `e(thta_50)`, `e(thta_95)`,
`e(thta_max)` when they are not.

`vce(robust)` clusters on the panel variable: the sandwich of the
transformed equation times $G/(G-1)\cdot(N-1)/(N-K)$.  `small` keeps
the variance and reports `t` with $N$ less the slopes degrees of
freedom and `F = chi2/df` (`e(F)`, `e(df_r)`).

    xtivreg invest capital (value = L.value)
    xtivreg invest capital (value = L.value L2.value), re ec2sls
    xtivreg invest capital (value = L.value), re nosa

`predict` after either estimator: `xb` (the default), `ue` ($y -
xb$, wherever it can be computed), and for the estimation sample `u`
(the panel mean of $y - xb$), `e` ($y - xb - u$) and `xbu`.

**Fixed effects** (`fe`).  Within transform (panel demeaning) of every
variable, then 2SLS on the demeaned system, with `N - K - N_g` degrees
of freedom in the variance for the absorbed means.  `vce(robust)` (or
`robust`) clusters on the panel variable, Stata's convention for
`xtivreg, fe`, with the factor $G/(G-1)\cdot(N-1)/(N-K)$, $K$ the
slopes and the constant.  `small` gives `t` statistics and an F from
`test`.  The constant is reported as Stata reports it for the fe
estimator (the mean of the dependent variable less the fitted means).
The header and `e()` carry what Stata's do: `e(sigma_u)` (the standard
deviation of the estimated panel effects), `e(sigma_e)`, `e(sigma)`,
`e(rho)`, `e(corr)` (of the effects with the prediction), `e(rss)`,
`e(r2_w)` (1 - rss/tss of the within regression; missing when
negative, which instrumental variables allow), `e(r2_b)`, `e(r2_o)`,
`e(chi2)` and `e(chi2_p)` (the Wald statistic over all the
coefficients, with `e(df_b)` degrees of freedom), `e(F_f)` and
`e(F_fp)` (the test that the panel effects are equal), `e(df_m)`,
`e(df_a)`, `e(df_rz)`, `e(rank)`, `e(N_clust)`, `e(g_min)`,
`e(g_avg)`, `e(g_max)`.  Under `vce(robust)` the variance is singular
over the constant (the within residuals sum to zero in every panel),
and `e(chi2)` is the Wald statistic of the coefficients it allows,
taken from the last, with `e(rank)` one less: Stata's number.  With
`small`, `e(F)` and `e(F_p)` (the Wald statistic of the slopes over
their number) take the place of `e(chi2)`.  A regressor or instrument
that does not vary within the panels is omitted: the regressor stays in
the table and in `e(b)` with a zero, and `: colnames e(b)` shows it as
`o.name`.

The `be` and `fd` estimators are not built.

The exogenous regressors may stand before the parentheses or after
them, and every list takes time-series operators:

    xtivreg y (x = L.x L2.x) w L.w, fe

(v1.6.120: `fe` omits what does not vary within the panels, where it
stopped; its `chi2` under `vce(robust)` and `F` with `small`.
v1.6.119: `vce(robust)`, `small` and `predict`'s options for `re`;
the stored results of `fe`; the robust standard errors of `fe` were
2.8 per cent too large on the Grunfeld panel, the factor having $N -
K - n$ where Stata has $N - K$.  Random effects from v1.6.118; until then a bare `xtivreg` was refused,
the table listed the exogenous regressors first, and the fe table
reported `t`.  Operators from v1.6.116; until then `L.x` in a list was
"not found", and what was written after the parentheses was not read:
`xtivreg y (x = z) w, fe` fitted the model without `w` and said
nothing.)

## `xtabond`: Arellano-Bond dynamic panel GMM

    xtabond y [x...], lags(1) [noconstant maxldep(#) twostep robust | vce(robust)]

Difference GMM for dynamic panels: the model in first differences,
with GMM-style (non-collapsed) instruments — at time $t$, the levels
$y_{i1},\dots,y_{i,t-2}$, optionally capped by `maxldep()` — and
strictly exogenous regressors instrumented by their own differences.
One-step estimation uses the Arellano-Bond $H$ weight (tridiagonal
$2,-1$); `twostep` re-weights with the one-step residual moments.
`robust`, or `vce(robust)`, gives the panel-clustered sandwich for the
one-step estimator and, with `twostep`, Windmeijer's (2005)
finite-sample correction, as in Stata.  The Sargan statistic is
reported and posted as `e(sargan)`; `e(N)` and `e(N_g)` are the
observations and the panels used.  The coefficients are under the names
the table shows: `_b[L.y]` for the lagged dependent variable and each
regressor under its own name.

The model has no constant, and **`noconstant` is required**: without
it the command is refused.  Stata's `xtabond` reports a constant unless
`noconstant` is given; its other coefficients are the same either way
(run 15 of the comparison), so with the option the two programs print
the same table.  The one-step and the two-step standard errors agree
with Stata's from v1.6.88 (the one-step ones were too large by the
square root of 2 before).

**Two-step standard errors.**  The conventional ones (`twostep` alone)
are known to be too small, and the table says so.  The second-step
weight is built from the first-step estimate, and the conventional
variance $V_2$ takes it as given.  With $D$ the derivative of the
second-step estimate with respect to the first, `twostep robust`
reports

$$V = V_2 + D V_2 + V_2 D' + D V_1 D',$$

$V_1$ being the robust variance of the first step.  (Until v1.6.104
`twostep robust` printed the uncorrected sandwich, with a note that
Stata's standard errors were not those.)  The correction is checked
against an independent computation in which $D$ is taken by finite
differences (`tools/referee_xtabond_windmeijer.py`).

Honest caveats: the AR(1)/AR(2) autocorrelation tests
are staged; only `lags(1)` is accepted in this release.  The
implementation is verified against an independently written GMM
referee to every reported digit (see `KNOWN_BUGS.md`, v1.6.42).

# Maximum likelihood estimators

`tea` implements logit, probit, and Poisson regression via a shared
Newton-Raphson driver. All three support `if`, `in` and
`vce(robust|cluster)`. Weights are not implemented for them yet and are
refused.

## `logit`

    logit voted income education
    logit y x1 x2 i.region, vce(cluster country)

Reports the maximum likelihood iteration trace, LR $\chi^2$ test against
the constant-only model, pseudo $R^2$, and the coefficient table with
$z$-statistics.

## `probit`

Same syntax, normal CDF instead of logistic CDF:

    probit y x1 x2 i.region

## `poisson`

For count outcomes:

    poisson accidents speed_limit population, vce(cluster state)

The link is $\log E[y \mid x] = x'\beta$; coefficients are
log-rate-ratios. $y < 0$ is rejected. Non-integer $y$ is permitted
(treated as the GLM extension).

**Important:** `tea`’s Poisson drops the $\log(y!)$ constant in the
log-likelihood, so the absolute `e(ll)` value differs from Stata’s, but
the coefficient estimates, SEs, and likelihood-ratio tests are
identical.

## Marginal effects via `margins`

After any of the above, `margins` produces average or at-the-mean
marginal effects:

    logit y x1 x2 i.region
    margins, dydx(*)                              // average marginal effects
    margins, dydx(x1)                             // just x1
    margins, dydx(*) atmeans                      // at-the-means MEs
    margins, dydx(region)                         // every level of a factor
    margins, dydx(*) post                         // leave the effects in _b[] and _se[]

For a continuous variable the effect is the derivative of the predicted
mean, taken through every term the variable is in (`c.x#c.x`,
`2.region#c.x`) and averaged over the estimation sample.  For a level of
a factor variable it is the change in the predicted mean when every
observation is moved from the base level to that level.  `atmeans` is
for models without factor variables or interactions.  `margins` follows
`regress`, `xtreg`, `areg`, `ivregress`, `logit`, `probit` and
`poisson`.

Standard errors use the delta method.

# Instrumental variables

`ivregress 2sls` implements two-stage least squares with a first-stage
$F$ diagnostic for weak instruments.

## Syntax

    ivregress 2sls y [exog_vars] (endog_vars = instruments) [exog_vars] [if] [in] [, options]

The parenthesized group is the key piece: variables to the left of the
`=` are endogenous; variables to the right are excluded instruments.
Exogenous regressors may be written before the group, after it, or both.
A row enters the sample only if the dependent variable, every regressor
and every instrument is observed.  Weights are not implemented and are
refused.

## Example

    * Wage equation: education is endogenous, parents' education is the IV
    ivregress 2sls wage exper exper2 (educ = momeduc dadeduc), vce(robust)

Output includes the coefficient table (with $z$-statistics from
asymptotic normality), the list of instrumented variables, the list of
instruments (included exogenous + excluded), and the first-stage
$F$-statistic for the weakest endogenous regressor.

## Interpreting the first-stage $F$

A common rule of thumb (Stock-Yogo): if the first-stage $F$ is below 10,
the instrument is weak and the IV estimates may have substantial
finite-sample bias. `tea` flags this in the output with a caret.

## Variance estimators

    ivregress 2sls y (x = z)                              // classical
    ivregress 2sls y (x = z), vce(robust)                 // robust
    ivregress 2sls y (x = z), vce(cluster country)        // clustered
    ivregress 2sls y (x = z), small                       // finite-sample forms

By default no finite-sample correction is applied: the residual variance
is RSS/$N$, the robust and clustered sandwiches carry no factor, and the
table reports $z$. With `small` the variance is RSS/$(N-K)$, the robust
form is scaled by $N/(N-K)$, the clustered form by
$G/(G-1)\cdot(N-1)/(N-K)$, and the table reports $t$, with $N-K$
degrees of freedom, or $G-1$ under `vce(cluster)`; `e(df_r)` holds the
number.

The sandwich form is $V = A \cdot B \cdot A$ where
$A = (\hat X'\hat X)^{-1}$ (using fitted endogenous columns) and $B$
uses residuals computed from the *original* $X$ (this is the correct
2SLS variance — not the naive OLS-on-fitted variance).

# Time series models

## ARIMA

    tsset year
    arima y, arima(p d q) [noconstant]
    arima y, arima(p d q) tolerance(1e-12) iterate(300)   // read, see below
    arima y x1 x2, arima(1 0 1)                   // ARMAX with two exog
    arima y, ar(1/2) ma(1)                        // the same model as arima(2 0 1)

Specifies an ARIMA$(p, d, q)$ model: AR order $p$, difference order $d$,
MA order $q$. Exogenous regressors can be included (then the model is
ARMAX).

**Method (since v1.6.37).** `arima` computes *exact maximum
likelihood* via the state-space engine: the ARMA process on the
differenced, mean-adjusted series is cast in companion form and the
exact Gaussian likelihood is evaluated by the Kalman filter with
stationary (Lyapunov) initialization — the same approach as Stata.
Stationarity and invertibility are enforced during optimization
through the partial-autocorrelation transform.  Conventions that still
differ from Stata (see COMPATIBILITY.md):

- Standard errors are the outer product of gradients by default (since
  v1.6.67, as in Stata); `vce(oim)` gives the observed information.
  Coefficients agree with Stata's to about four digits and the log
  likelihood to ten: the two optimizers stop at slightly different
  points on a flat maximum.

- Standard errors for constants/exog in ARMAX are asymptotic.

`ar()` and `ma()` take the lags as a list: `ar(1/2)`, `ar(1 2)`, or
with a gap, `ar(1 3)`, which is an AR(3) whose second coefficient is
0 (from v1.6.108; `sarima()` cannot be combined with a gap).  The
coefficients are `_b[ar1]` and `_b[ar3]`, or `_b[ARMA:L.ar]` and
`_b[ARMA:L3.ar]` as in Stata.  `e(b)` and `e(V)` have sigma as their
last column, as Stata's do (from v1.6.109).  A sample with a hole in it is refused, a missing value or a
missing period between the first and the last observation: until
v1.6.104 the rows on either side were joined without a word.  Rows
without data at the end of the sample are left out, as they are when
`tsappend` has added them.

**Forecasts.**  After `arima`,

    tsappend, add(8)                  // eight more periods, every variable missing
    predict f                         // xb: the one-step forecast of the modeled series
    predict fy, y                     // the forecast in levels, when the model has d = 1
    predict e, residuals              // also r, resid, ...; yresiduals in levels

In the rows beyond the data the forecast is the one the model gives
from the last observation on.  `mse`, `stdp`, `dynamic()`, `t0()` and
`structural` are not there and are refused.  `tsappend, add(#)` adds
the periods to every panel; `last()` is not there.

**Convergence options.** Stata's `tolerance()`, `ltolerance()`,
`nrtolerance()` and `iterate()` are read, so a do-file that gives them
runs.  They change nothing: after its quasi-Newton search tea takes
Newton steps until the gradient is at rounding level, which is tighter
than a tolerance one would write.  An `iterate()` below 100 is refused,
because tea would not stop there.  With its default tolerances Stata
stops a little before the maximum, so its coefficients differ from
tea's in the fifth digit while the log likelihood agrees to ten; with
`tolerance(1e-12) ltolerance(1e-14) nrtolerance(1e-13)` Stata prints
tea's coefficients (`COMPATIBILITY.md`, blocks d4 and d7 of the
comparison).

## Seasonal models: `sarima()`

    arima lp, arima(0 1 1) sarima(0 1 1 12)       // the airline model

Multiplicative seasonal ARIMA$(p,d,q)\times(P,D,Q)_s$: the seasonal
polynomials multiply the regular ones and the product is expanded
onto the same exact-ML engine; seasonal differencing is applied after
regular differencing.  Limits: $p+Ps \le 15$ and $q+Qs \le 15$.  The
canonical airline fit matches the exact-ML references to reported
precision (test 75).  Note that tea, like Stata, includes a constant
unless `noconstant`; statsmodels' SARIMAX defaults to no trend, so
likelihood comparisons should use `noconstant`.

## Example

    * US growth ARIMA(1,0,0)
    tsset year
    arima growth, arima(1 0 0)

The output groups coefficients into “ARMA model” (constant + exog), “AR”
($\phi_i$), “MA” ($\theta_j$), and `/sigma` (the innovation standard
deviation).

## `newey`: HAC standard errors

    newey y x1 x2, lag(#)

OLS point estimates with Newey-West (Bartlett kernel) standard
errors; `lag(0)` reproduces White/robust.

## Unit-root tests

    dfuller y [, lags(#) trend]
    pperron y [, lags(#) trend]

Augmented Dickey-Fuller and Phillips-Perron.  MacKinnon-style
critical values are tabulated; the reported approximate p-value uses
an interpolation that can differ from Stata's in the third decimal
(documented in COMPATIBILITY.md).

## Filters: `tsfilter`

    tsfilter hp new = y [, smooth(#)]
    tsfilter bk new = y [, minperiod(#) maxperiod(#)]
    tsfilter hamilton new = y [, h(#) p(#)]

Hodrick-Prescott, Baxter-King, and Hamilton-regression filters; each
creates the cyclical component under the new name.

## VARs, Granger causality, and impulse responses

    var y1 y2 [y3 ...], lags(numlist) [dfk small]
    vargranger
    irf create NAME, set(FILE[, replace]) [step(#) replace]
    irf set FILE[, replace]
    irf create, step(#)
    irf table [irf|oirf]
    lpirf y, step(#) [lags(1/#) newey]

`lags()` takes the lags in the model: `lags(2)` is lag 2 alone,
`lags(1/2)` lags 1 and 2 (the default), `lags(1 3)` lags 1 and 3.
Standard errors use the ML residual variance (divisor $T$) and the table
reports $z$; `dfk` divides by $T-K$ instead, and `small` reports $t$.
Stored: `e(N)`, `e(ll)`, `e(aic)`, `e(hqic)`, `e(sbic)`, `e(fpe)`,
`e(detsig)`, `e(detsig_ml)`, `e(neqs)`, `e(mlag)`, `e(tmin)`, `e(tmax)`,
per equation `e(rmse_#)`, `e(r2_#)`, `e(ll_#)`, `e(chi2_#)`, `e(k_#)`,
`e(obs_#)`, and the coefficients as `_b[y1:L.y2]`, `_b[y1:L2.y1]`,
`_b[y1:_cons]` with their `_se[]`.  As matrices (see "Stored matrices"):
`e(b)`, in which the coefficients of an equation stand as Stata lists
them (the lags of the first variable, the lags of the second, ..., the
constant), `e(V)`, and `e(Sigma)`.

`var` leaves no estimate that `predict`, `test` or `estimates store`
can use, and it replaces the `e()` results: after `regress`, then
`var`, those commands say that there are no estimates.  (Until v1.6.93
they went on with the regression.)  In the same way `vargranger` and
`irf create` ask that the `var` be the last estimation.

`irf create NAME, set(FILE)` writes the responses to an irf file under
that name, as Stata does: a Stata dataset, `FILE.irf`, with a row for
each step, impulse and response and the variables `irfname`, `step`,
`impulse`, `response`, `irf`, `oirf`, `cirf`, `coirf` (the two
cumulated) and `fevd` (the share of the impulse in the variance of the
forecast error of the response).  `use FILE.irf` reads it.  A second
`irf create` adds its results to the file; a name that is there is an
error unless `replace` is given; `set(FILE, replace)` starts the file
anew.  `irf set FILE` names the file once for the `irf create` lines
after it.  tea computes no standard errors of the responses, and the
file has no `stdirf`, `stdoirf`, ... .  `irf create, step(#)` with no
name keeps the responses in memory for `irf table`.

`lpirf` takes one variable and estimates the response to its own
shock, as Stata's `lpirf` does for one variable: the response at step
$h$ is the coefficient of `L.y` in the regression of $y_{t+h-1}$ on the
lags `lags(1/#)` and a constant.  Every step uses the same rows (those
that have the furthest lead), and the variance divides by $T$.  It
leaves `e(b)`, the responses at steps 1 to `step()`, `e(V)`, with the
covariances between steps, and `e(N)`.  `lags(#)` with # above 1 is lag
# alone in Stata, a model tea's `lpirf` does not have: it is refused,
and `lags(1/#)` is the way to write the lags 1 to #.  With no
`lags()` the lags are 1 and 2, and with no `step()` there are 8 steps,
as in Stata.  `newey` is tea's
own option: Newey-West errors at lag $h$ (what tea reported until
v1.6.93), with no covariance between steps (those elements of `e(V)`
are missing).

`var` estimates a reduced-form VAR by per-equation OLS;
`vargranger` reports the Granger exclusion Wald tests; `irf`
computes (orthogonalized) impulse responses from the last VAR; and
`lpirf` estimates local-projection impulse responses (Jorda).  One documented convention difference: tea's
posted `Sigma` uses the ML divisor $T$ (Stata reports the same
matrix; see COMPATIBILITY.md for the small-sample discussion).

## Cointegration rank: `vecrank`

    vecrank y1 y2 [y3 ...], lags(#)

Johansen trace statistics with the standard critical-value table.
Stored: `e(N)`, `e(k_eq)`, `e(n_lags)`, `e(k_ce95)` (the rank the trace
test selects at 5%), `e(k_cesbic)`, `e(k_cehqic)`, and the vectors
`e(trace)`, `e(max)`, `e(lambda)` (ranks 0 to $m-1$) and `e(k_rank)`,
`e(ll)`, `e(aic)`, `e(hqic)`, `e(sbic)` (ranks 0 to $m$).
Full VECM estimation is not implemented; `vecrank` answers the rank
question and the "Escape hatches" chapter covers the rest.

# State-space models

Everything in this chapter runs on one engine (`src/kalman.c`): a
univariate-sequential Kalman filter with exact diffuse initialization
(Durbin-Koopman), a matching smoother, and exact maximum likelihood
throughout.  `arima` uses the same engine.  For `ucm`, `sspace` and
`dfactor` standard errors are OIM (observed information via the
numerical Hessian of the exact likelihood, delta method for transformed
parameters); Stata defaults to OPG for some of these commands, so point
estimates and log likelihoods are the comparable quantities.  `arima`
reports OPG standard errors by default and OIM with `vce(oim)`.  Every estimator here is
verified against independent references in the regression suite
(tests 72-75) — statsmodels where its optimizer succeeds, and the
large-kappa limit of the diffuse likelihood where it does not (see
COMPATIBILITY.md for two documented cases where tea's answer is the
verifiably correct one).

## `ucm`: unobserved components

    ucm y, model(ntrend|llevel|lltrend|rwalk|rwdrift)
           [seasonal(#) cycle smstate(NEW)]

Harvey structural models: the trend family, an optional dummy
seasonal of period `#`, and since v1.6.41 an optional damped
stochastic cycle (`cycle`), reported as `damping`, `frequency`, and
`var(cycle)` with delta-method SEs.  `smstate(NEW)` saves the
smoothed level.  The Nile local level reproduces the Durbin-Koopman
book values exactly.

## `sspace`: general linear state-space models

    constraint 1 [y]u = 1
    sspace (u L.u, state) (y u, noerror noconstant),
           constraints(1) covstate(diagonal) [diffuse smstates(stub)]

State equations (marked `, state`) are linear in lag-1 states;
observation equations are linear in contemporaneous states, with
optional constants and per-equation `noerror`.  Every equation has a
constant unless it says `noconstant`, a state equation too, as in
Stata: in the example the constant of `u` gives `y` its mean.  (Until
v1.6.108 a state equation of this form had no constant, with or
without the option; a do-file that left `noconstant` out fitted another
model in tea than in Stata.  A constant in both the state and the
observation equation is not identified.)  With `covstate(diagonal)` the variances
are parameters that a constraint can name, under Stata's names (from
v1.6.112):

    constraint 3 [/state]var(u) = 0.25
    constraint 4 [/state]var(u) = 0.1*[/observable]var(y)

The first fixes a variance at a number, the second ties two by a
ratio; several may be given, and ones that contradict each other are
refused.  A constraint that mixes a variance with a coefficient, or
three variances, is not built.  Identification is
the user's job through the `constraint` subsystem, as in
Stata.  `covstate(identity)` (the default) fixes state disturbance
variances at 1; `covstate(diagonal)` frees them.  The filter starts
as in Stata, and as in the error form below: a state with its roots
inside the unit circle starts at its stationary mean and covariance;
where the transition has a root on the circle, that direction starts
diffuse (exact diffuse initialization) and the rest stationary.
`diffuse` makes every state diffuse (a tea extension — Stata's sspace
has no such option; until v1.6.108 a random walk needed it).  A model
whose likelihood cannot be evaluated at any start, such as one with no
error anywhere, is an error (430).  Higher lags are written with auxiliary identity
states.  The AR(1) written as `sspace` reproduces `arima` to every
reported digit, standard error included.

### The error form

    scalar lambda = 40
    constraint 1 [s1]L.s1 = 2
    constraint 2 [s1]L.s2 = -1
    constraint 3 [s2]L.s1 = 1
    constraint 4 [y]s1 = 1
    constraint 5 [y]e.y = [s1]e.s1*lambda
    sspace (s1 L.s1 L.s2 e.s1, state noconstant)  ///
           (s2 L.s1, state noconstant)            ///
           (y s1 x1 L.y e.y, noconstant)          ///
           if year >= 1995, constraints(1/5)

A model may be written with its errors in the equations, as in Stata:
`e.NAME` is the error of the equation of `NAME`, and it has a
coefficient.  The errors are independent with variance 1, so the
coefficient is a standard deviation; its sign is not identified, and
tea reports the first free one as positive.  An equation without an
`e.` term has no error.  An observation equation takes variables beside
the states: regressors, with time-series operators, so also lags of
the dependent variable.  A state equation takes lagged states and its
error.  Every equation has a constant unless it says `noconstant`, a
state equation too, as in Stata: `(lev L.lev e.lev, state)` with the
coefficient of `L.lev` held at 1 is a level with a drift.  (v1.6.106
and v1.6.107 asked for `noconstant` in a state equation.)

Every coefficient is a parameter that a constraint can fix or tie to
another, those of the errors too; the example above ties two standard
deviations by a ratio, which makes it the Hodrick-Prescott filter with
smoothing 1600.  `if` and `in` choose the sample, which must be one
stretch of periods; a missing value inside it is a missing observation.

The states start at their stationary distribution where the roots of
the transition matrix are inside the unit circle, and diffuse (the
exact method of Koopman and Durbin) where they are on it.  A model may
have both: a trend and a stationary component beside it.  The space of
the states is split into the part the stable roots act on, which
starts at its stationary distribution, and the rest, which starts
diffuse.  (v1.6.106 refused such a model.)  `diffuse` makes every state
start diffuse, which is another likelihood.  A level that moves by a
stationary AR(1) has, this way, the likelihood of `arima` on the
differences, less $\ln(2\pi)/2$ for the one diffuse observation.  The
log likelihood is the one Stata reports: on thirty models of a
multivariate filter of GDP the two programs agree to twelve digits,
and the estimates to five or six (Stata stops a little before the
maximum).  Standard errors are from the observed information.

After such a model,

    predict trend, states smethod(smooth) equation(s1) rmse(se)
    predict st*, states smethod(smooth)            // every state: st1, st2
    predict ahead, states                          // smethod(onestep), the default
    predict now if year > 1990, states smethod(filter)
    predict fit                                    // xb, the default
    predict u, residuals rmse(su)
    predict z, rstandard
    estat ic

`predict` gives the states in the rows of the estimation sample: given
the data before each period (`smethod(onestep)`, the default, as in
Stata), up to it (`filter`) or all of them (`smooth`); with `rmse()`
their standard errors.  In the periods in which a state is still
diffuse as the period begins (the first, for a local level), `onestep`
and `filter` leave the states and their standard errors missing, as
Stata does.  `if` and `in` choose the rows that
get a value; the states are computed on the whole sample.

Without `states`, `predict` is for the observed variables (from
v1.6.110): `xb`, the default as in Stata, is the constant and the
regressors of the observation equation and the states of `smethod()`
times their coefficients; `residuals` is the variable less `xb`;
`rstandard` is the one-step residual made to have unit variance (with
several observed variables, through the Cholesky factor of their joint
variance).  `equation()` names observed variables here, and one name
without it is the first equation.  `rmse()` is Stata's: the root of
the variance that the uncertainty of the states (by the `smethod()`)
gives the prediction, plus the variance of the observation's error;
the same number for `xb` and for the residuals.  (v1.6.110 and 1.6.111
left the observation's error out of the `rmse()` of `xb`.)  The
diffuse periods are missing as for the states.  `rstandard` is from
the one-step residuals and may not be combined with another
`smethod()` (error 184, as in Stata).  `xb` and `residuals` with
`smethod(filter)` are tea's: Stata makes neither.  Not built:
`dynamic()`.

The coefficients have Stata's names: `_b[s1:L.s1]`, `_b[lgdp:e.lgdp]`,
`_b[s1:_cons]`, and the same written `[s1]L.s1` in an expression (in a
`constraint` that form names the parameter).  tea's older names,
`_b[s1_Ls1]` and the like, still work.  In the covariance form the
variances are `_b[/state:var(u)]` and `_b[/observable:var(y)]`, and
`e(b)` is in Stata's order from v1.6.110: the state equations, then
the observation equations, then the variances (until v1.6.109 the
observation equations came first).
`e(b)` holds the coefficients in the order of the equations as written:
for a state equation the lagged states and the error, for an
observation equation the states, the regressors, the constant and the
error.  `e(ll)`, `e(N)`, `e(rank)` (the parameters estimated) are left
as well.

A state equation takes variables too (from v1.6.111):

    sspace (u L.u x e.u, state) (y u, noconstant), constraints(1)

`x` adds its coefficient times its value to the state of the period,
as the constant does; `L.x` of a variable is the variable lagged.  In
`e(b)` the variables stand after the lagged states and before the
constant.  A variable in a state equation must be there in every
period of the sample.  Where the state is stationary it starts as in
Stata (from v1.6.112): the period before the sample it is at the mean
it has with the variables at their means over the sample, and the
first period is one step from there, with the variables' first
values.  (v1.6.111 started it at the mean with the variables at their
first values, which is another likelihood: on the test model -634.795
against Stata's -635.001.)  With a unit root the start does not
matter.

`covstate()` and `covobs()` other than `identity`, `noerror` (an
equation without an error is written without its `e.` term; with the
option Stata returns 184, and so does tea from v1.6.111, which had
ignored it), and `smstates()` are not for the error form.  Constraints
may fix every parameter: tea then runs the filter with nothing to
estimate (Stata returns error 3200).  The covariance form above takes no `if` or `in`.

## `dfactor`: dynamic factor models

    dfactor (y1 y2 y3 = [exog] [, noconstant ar(1)]) (f1 [f2] = , ar(p))

Up to four factors with full interacting VAR(p) dynamics (p at most
4), `Var(v) = I` normalization, optional AR(1) idiosyncratic errors
in the observation equations (`ar(1)` in the observation-equation
options), and `smfactor(stub)` for smoothed factors.  Sign
convention: the first loading on each factor is kept positive.
Multi-factor models generally need identifying constraints
(`constraints()`), the reason the constraint subsystem exists.

## `constraint`: linear constraints

    constraint 1 [y]u = 1
    constraint 2 [f1]L.f2 = [f2]L.f1
    constraint list
    constraint drop 1

Stata's constraint language: definitions are stored per session,
referenced by `constraints(numlist)` in estimation commands, applied
by reparameterizing onto the null space (so the optimizer never sees
the constrained directions), and constrained coefficients print
`(constrained)` in tables.  Variance parameters cannot be
constrained in this release; the standard deviations of a model written
in the error form of `sspace` can.

A side of a constraint is a sum of terms.  A term is a parameter, a
number, or a parameter times or divided by anything that evaluates to a
number: `2`, a scalar, `(1-rho)`, `40*k`.

    constraint 5 [y]L.y = rho
    constraint 6 [y]s2 = -rho
    constraint 7 [y]e.y = [s1]e.s1*40*k*(1-rho)

The scalars are read when the model is fitted, not when the constraint
is defined, so a loop can change `k` between two fits that use the same
constraint.  Two parameters multiplied, or a parameter under a
division, are refused: the constraints are linear.  (Until v1.6.105 a
term was a number, a parameter, or a number times a parameter.)

# Post-estimation

## `predict`

After any estimator, `predict` generates a new variable with the model
prediction or a residual:

    * After regress
    regress y x1 x2
    predict yhat                          // linear prediction (default: xb)
    predict resid, residuals              // residuals
    predict resid, r                       // same, shorter

    * After logit/probit
    logit voted income
    predict p                              // Pr(y=1)
    predict xb, xb                         // linear index

    * After xtreg fe
    xtreg y x1, fe
    predict u, u                           // estimated u_i
    predict e, e                           // idiosyncratic residual
    predict ue, ue                         // u_i + e_it

After `arima`: `xb`, `y`, `residuals`, `yresiduals` (see ARIMA).  After
`sspace` in the error form: `xb`, `states`, `residuals`, `rstandard`
with `smethod()`, `equation()` and `rmse()` (see `sspace`).

## `estat ic`: information criteria

    regress y x1 x2
    estat ic

Akaike's and Schwarz's criteria of the last estimates, from their log
likelihood `e(ll)`, the number of parameters estimated `e(rank)` and
the number of observations: AIC $= -2\,ll + 2k$, BIC $= -2\,ll + k\ln N$.
It works after `regress`, `arima`, `sspace` and any other estimator
that leaves the two; after one that does not, it says which is
missing.  As in Stata the results are in the matrix `r(S)`, one row of
six: $N$, the log likelihood of the model without regressors (missing
where there is none), the log likelihood, $k$, AIC, BIC.  tea leaves
the scalars `r(aic)`, `r(bic)`, `r(ll)`, `r(df)` and `r(N)` beside it.

## `table`: frequencies and statistics by one or two variables

    table rep78                                  // frequencies
    table rep78 foreign                          // a cross-tabulation
    table foreign, statistic(mean price) statistic(sd price)
    table rep78 foreign, statistic(median mpg) nformat(%9.1f)
    table (rep78) (foreign)                      // Stata's parentheses
    table () (foreign), statistic(mean price mpg)

(From v1.6.117: the one-way and two-way forms of the command Stata
has had since its release 17.)  The first variable gives the rows, the
second the columns; `()` leaves a dimension empty.  Without
`statistic()` the cells are frequencies.  The statistics:

    frequency percent
    mean sd variance semean cv median min max range total count
    p1 .. p99   q1 q2 q3   iqr

`frequency` counts the observations of a cell and `percent` is that
over all the observations of the table; the others are of the
variables named, over the observations of the cell in which the
variable is there.  With a column variable and several statistics,
each row level has a line to a statistic.  A total row and column are
added unless `nototals`.  Observations in which a row or column
variable is missing are left out unless `missing`.  `nformat(%9.2f)`
formats every statistic but the counts; `nformat(%9.2f mean sd)` only
those named.  Value labels are shown.  `r(N)`, `r(r)` and `r(c)` are
left.

Not built, each with a message: more than one variable to a dimension,
a third dimension, `result`, `var` or `statistic` as a dimension,
`command()`, weights, the other options of Stata's `table`, and the
collection Stata leaves for `collect`.

## `estat` after `regress`: tests of the regression

    regress y x1 x2
    estat vif                       // variance inflation factors
    estat hettest                   // Breusch-Pagan / Cook-Weisberg
    estat hettest x1, iid           // on a variable; Koenker's N R2
    estat hettest, rhs fstat        // on the regressors; the F form
    estat ovtest                    // Ramsey's RESET
    estat ovtest, rhs               // with powers of the regressors
    estat imtest                    // Cameron-Trivedi decomposition
    estat imtest, white             // with White's test
    estat dwatson                   // Durbin-Watson          (tsset)
    estat bgodfrey, lags(1/4)       // Breusch-Godfrey        (tsset)
    estat durbinalt, lags(1/4)      // Durbin's alternative   (tsset)
    estat archlm, lags(1 4)         // Engle's test for ARCH  (tsset)

(From v1.6.113.)  Each rebuilds the regression from the data in
memory, over the rows the fit used; if the residuals so found are not
the fit's -- the data have changed since -- it says so and stops.
They are for `regress`.  After analytic weights `vif`, `ovtest` and
`hettest` are the weighted ones and `dwatson` is that of the residuals,
as in Stata; `bgodfrey`, `durbinalt` and `archlm` are those of the
residuals too; `imtest` is refused there as in Stata (101).  After
frequency weights `vif`, `ovtest` and `hettest` are built (the
regression of the rows written out); the others not, nor any after
sampling or importance weights.  After robust or clustered
standard errors `hettest` (error 498), `bgodfrey`, `durbinalt` and
`archlm` (198) are refused, as in Stata; the others do not depend on
the standard errors.

- **`estat vif`**: for each regressor $1/(1-R_j^2)$, $R_j^2$ from its
  regression on the others, largest first, and their mean; in
  `r(vif_1)`, `r(name_1)`, ... in that order.  `uncentered` takes the
  sums of squares about zero and lists the constant too; a regression
  through the origin needs it.
- **`estat hettest`**: with $e^2$ the squared residuals, half the
  explained sum of squares of the regression of $e^2/(RSS/N)$ on the
  fitted values, $\chi^2(1)$ under normal errors.  `rhs` puts the
  regressors in place of the fitted values, a varlist the variables
  named ($\chi^2$ with as many degrees of freedom).  `iid` is $N R^2$
  of $e^2$ on them, which does not need normality; `fstat` the $F$ test
  of that regression.  Results: `r(chi2)`, `r(df)`, `r(p)`; with
  `fstat`, `r(F)`, `r(df_m)`, `r(df_r)`, `r(p)`.
- **`estat ovtest`**: the $F$ test of the squares, cubes and fourth
  powers of the fitted values added to the regression; with `rhs`, of
  those of every regressor (the ones that add nothing, as the powers of
  a dummy, are dropped).  Results: `r(F)`, `r(df)`, `r(df_r)`, `r(p)`.
- **`estat imtest`**: Cameron and Trivedi's decomposition of the
  information matrix test into three parts, each $\chi^2$, and their
  sum.  Heteroskedasticity: White's test, $N R^2$ of $e^2$ on the
  regressors, their squares and their products two by two.  Skewness:
  $N$ times the uncentered $R^2$ of $e^3 - 3s^2e$ on the regressors and
  the constant.  Kurtosis: the same of $e^4 - 6s^2e^2 + 3s^4$ on the
  constant.  ($s^2 = RSS/N$.)  Results: `r(chi2_h)`, `r(df_h)`, and the
  same with `_s`, `_k` and `_t` (the total).  With `white` White's test
  is shown by itself too, in `r(chi2)`, `r(df)`, `r(p)`.
- **`estat dwatson`**: $\sum (e_t - e_{t-1})^2 / \sum e_t^2$, in `r(dw)`,
  with `r(k)` and `r(N)`.
- **`estat bgodfrey`**: $N R^2$ of the regression of $e_t$ on the
  regressors and $e_{t-1},\ldots,e_{t-p}$, $\chi^2(p)$, for each $p$ of
  `lags()` (1 without it).  The lags before the sample are taken as
  zero; `nomiss0` leaves those periods out.
- **`estat durbinalt`**: from the regression of `bgodfrey`, the $F$
  test of the lagged residuals times their number, $\chi^2(p)$; with
  `small` the $F$ itself, in `r(F)` with `r(df_r)`.
- **`estat archlm`**: $n R^2$ of the regression of $e_t^2$ on its $p$
  lags, over the $n$ periods that have them, $\chi^2(p)$.

The last two leave matrices with a column to a lag, as Stata does:
`r(chi2)` (`r(arch)` for `archlm`), `r(df)`, `r(p)`, `r(lags)`.

    estat summarize                 // the variables of the model, over the sample
    estat vce                       // the covariance matrix of the estimates
    estat vce, correlation

These two work after any estimates.  `estat summarize` leaves
`r(stats)`, a row to a variable with its mean, standard deviation,
minimum and maximum; `estat vce` leaves `r(V)`.

## `estat` after `ivregress`

    ivregress 2sls y x1 (y2 = z1 z2)
    estat firststage                // how strong the instruments are
    estat endogenous                // is y2 endogenous?
    estat overid                    // are the extra instruments valid?

(From v1.6.115, for two-stage least squares.  With the conventional
covariance matrix the tests are the ones below; after `vce(robust)`
`estat endogenous` and `estat overid` give Stata's robust tests, from
v1.6.116.)

- **`estat firststage`**: for each instrumented variable its regression
  on all the instruments: $R^2$, adjusted $R^2$, the partial $R^2$ of
  the excluded instruments given the exogenous regressors, and the $F$
  test of the excluded instruments.  Below, the smallest eigenvalue of
  Cragg and Donald's matrix, which with one instrumented variable is
  that $F$.  Results: `r(singleresults)`, a row to a variable with the
  columns in that order and then the degrees of freedom and the
  p-value (and an eighth column, as Stata's matrix has, missing in
  every case seen); `r(mineig)`.  The critical values of Stock and Yogo are not
  shown.
- **`estat endogenous`**: with $Q$ the fall in the residual sum of
  squares of least squares when the first-stage residuals are added to
  the regressors, Durbin's $\chi^2 = N Q / RSS$ and the Wu-Hausman
  $F = (Q/p)/((RSS-Q)/(N-K-p))$, $p$ the number of instrumented
  variables.  Results: `r(durbin)`, `r(p_durbin)`, `r(wu)`, `r(p_wu)`,
  `r(df)`, `r(wudf_r)`.
- **`estat overid`**: Sargan's $\chi^2$, $N$ times the uncentered $R^2$
  of the residuals on the instruments, and Basmann's, with as many
  degrees of freedom as there are instruments beyond the instrumented
  variables.  Results: `r(sargan)`, `r(p_sargan)`, `r(basmann)`,
  `r(p_basmann)`, `r(df)`.

After `vce(robust)`, as in Stata: `estat endogenous` gives the robust
score test, $\chi^2(p)$ (`r(r_score)`, `r(p_r_score)`), and the robust
regression $F$, the test of the first-stage residuals added to the
regression with the HC1 covariance matrix (`r(regF)`, `r(p_regF)`,
`r(regFdf_n)`, `r(regFdf_d)`); `estat overid` gives Wooldridge's score
test (`r(score)`, `r(p_score)`, `r(df)`); `estat firststage` gives
the robust $F$ of the excluded instruments, and no minimum eigenvalue.
After clustered standard errors `estat endogenous` gives the
regression $F$ alone, with the clusters less one as its degrees of
freedom; `estat firststage` and `estat overid` there are not built and
say so.  With as many instruments as instrumented variables
`estat overid` is error 498, as in Stata.
`ivregress` leaves `e(instd)`, `e(insts)` and `e(exogr)` as Stata does.

Not built: `estat szroeter`, the test of a subset in `estat
endogenous`, and the
subcommands of the other estimators (`estat endogenous`, `estat
overid`, `estat classification`, ...).  `small` of `bgodfrey` and
`mtest()` of `hettest` are refused.

## Hypothesis tests

`test` performs Wald tests on linear restrictions:

    regress y x1 x2 x3
    test x1 = 0                                    // single restriction
    test x1 = 1, x2 = 0                            // joint restriction
    test x1 x2 x3                                  // x1 = x2 = x3 = 0

`lincom` computes linear combinations with their SEs and 95% CIs:

    lincom x1 + x2 - x3
    lincom 0.5*x1 + 0.5*x2

# Output and reproducibility

## Saving estimates

The `estimates` (alias `est`) command suite saves and manages named
estimation results:

    regress y x1
    estimates store m1

    regress y x1 x2
    estimates store m2

    regress y x1 x2 x3
    estimates store m3

    estimates dir                          // list stored estimates
    estimates table m1 m2 m3, stats(N r2 rmse) star
    estimates restore m1                   // load m1 back to last_est
    estimates drop m2                      // remove m2
    estimates drop _all                    // remove all

## `estout`: publication tables

For papers, use `estout` to produce LaTeX, markdown, or plain
side-by-side tables:

    estout m1 m2 m3                                         // default: LaTeX
    estout m1 m2 m3, format(latex) stats(N r2 rmse)
    estout m1 m2 m3, format(markdown) se star
    estout m1 m2 m3, format(plain) t

    estout m1 m2 m3 using "table.tex", stats(N r2)         // write to file
    estout m1 m2 m3, title("Regression results") label(tab:main)

    * Subset of coefficients
    estout m1 m2, keep(x1 x2 _cons) stats(N r2)
    estout m1 m2, drop(_cons)                              // drop constant row

Options:

<div class="center">

| Option                         | Effect                                        |
|:-------------------------------|:----------------------------------------------|
| `format(latex|markdown|plain)` | output format (default: `latex`)              |
| `se`, `t`, `p`                 | show SEs / $t$-stats / $p$-values below coefs |
| `star`                         | add significance stars (10%, 5%, 1%)          |
| `stats(N r2 r2_a rmse F …)`    | footer rows                                   |
| `title(...)`, `label(...)`     | LaTeX caption + reference label               |
| `keep(...)`, `drop(...)`       | restrict coefficient rows                     |
| `nomtitles`, `mtitles(...)`    | override per-model column labels              |
| `using FILE`                   | write to file instead of stdout               |

</div>

LaTeX output produces a stand-alone `tabular` block you can `\input` in
your paper.

## `log`

    log using "session.log", replace
    * commands and their output are captured...
    log close

Captures both the commands you ran (echoed with a `. ` prefix) and the
output they produced.

# Random numbers and Monte Carlo

## Reproducibility

    set seed 12345                                  // fix the PRNG state

`tea` uses a 64-bit PCG generator. `set seed N` is deterministic — the
same seed always produces the same sequence, across runs, machines, and
`tea` versions.

## Functions

    generate u = runiform()                         // Uniform[0, 1)
    generate z = rnormal()                          // Standard normal
    generate w = rnormal(5, 2)                      // Normal(mean=5, sd=2)

Normal draws use Box-Muller with caching. All three functions are
available in any expression context (`generate`, `replace`,
`egen rowfirst/rowlast`, etc.).

## A Monte Carlo example

    * OLS slope sampling distribution under known DGP
    set seed 42
    clear
    set obs 1000

    * True model: y = 2*x + eps,  eps ~ N(0, 1)
    generate x = rnormal()
    generate eps = rnormal()
    generate y = 2*x + eps

    regress y x
    display "Estimated beta = " _b[x] " (true is 2.0)"

# Graphics

Five commands cover the everyday cases, drawn by `tea`'s own
dependency-free SVG engine:

    scatter   y1 [y2 ...] x [if] [in] [, options of twoway, noview]
    line      y1 [y2 ...] x [if] [in] [, sort, options of twoway, noview]
    tsline    y1 [y2 ...]   [if] [in] [, options of twoway, noview]
    histogram v             [if] [in] [, bin(#) frequency normal ..., noview]
    kdensity  v             [if] [in] [, kernel() bwidth(#) normal ..., noview]

Output is a vector SVG — publication quality by default, and identical
byte-for-byte across platforms (plots are covered by golden-file
regression tests).  In the interactive REPL the plot opens in your OS
viewer; `saving(FILE)` writes to a named file instead, and `noview`
suppresses the viewer.  In do-files plots are only ever written to
files, never opened, so batch output stays deterministic.  In the
browser edition plots appear in the panel beside the terminal.

`scatter` and `line` are `twoway` graphs of one plot and take every
option of `twoway` (next section): colors, markers, patterns, titles,
legend, reference lines, axis labels, `name()`.

- Each y variable is a series: `line gdp consumption year`.  A style
  option takes one value for each of them, in order:
  `lcolor(navy maroon) lpattern(solid dash)`; a series the list does
  not reach keeps the default.
- More plots follow after `||`, each with its own `if`, `in` and
  options: `scatter y x || lfit y x || qfit y x, lpattern(dash)`.
- Time-series operators work: `line D.gdp year`.
- Weights: `scatter y x [aweight=pop]` sizes each marker, its area in
  proportion to the weight (the largest of the graph has a radius of
  14 points); `lfit` and `qfit` with weights are the weighted fits.
  `aweight`, `fweight` and `pweight` are taken; a point with a missing
  or zero weight is left out.  So is a point with a negative weight,
  and the warning says so (Stata draws the graph too); a fit with a
  negative weight is an error (402).  `line` takes a weight, as in
  Stata, and draws the same line, with a note that the weight had no
  effect; `tsline` and `lowess` take none.
- `line` joins its points in the order of the data; `sort` orders them
  by x first.
- When no title is given for an axis it is the variable's label (its
  name if it has none); the y axis has one when the graph has one y
  variable.  `xtitle("")` gives none.
- An x variable with a date format (`%tq`, `%td`, ...) is written as
  dates on the axis.

`tsline y1 y2` is `line y1 y2 timevar`, with the time variable that
`tsset` declared; `ttitle()`, `tlabel()`, `tline()` and `tscale()` are
the x axis's options under their time names.

### histogram

    histogram v [if] [in] [fweight] [, bin(#) | width(#) start(#) | discrete]
                             [density | fraction | frequency | percent]
                             [normal] [kdensity] [addlabels] [gap(#)]
                             [color() lcolor()] [by(vars)] [options of twoway]

The bins are Stata's.  Without `bin()` or `width()` there are
`min(sqrt(N), 10*log10(N))` of them, rounded down, starting at the
smallest value (or `start()`) and reaching the largest.  `width(#)`
fixes the width instead; `bin()` and `width()` together are an error,
and so is a `start()` above the smallest value.  `discrete` draws one
bar for each value, centered on it, the step being the smallest
difference between two values unless `width()` gives it.

The height of a bar is a density by default (the bars' area is 1), or
a `fraction`, a `frequency` (count) or a `percent`.  `normal` draws the
normal density with the sample's mean and standard deviation over the
bars, on their scale.  `bins(#)` and `freq` are accepted as before.

The command prints what it used, `(bin=14, start=.93, width=106.126)`,
and leaves it in `r(N)`, `r(bin)`, `r(width)`, `r(start)`, `r(min)`,
`r(max)` and `r(area)`.  Stata's `histogram` leaves nothing in `r()`;
its command for the bins as numbers is `twoway__histogram_gen`, which
tea has too:

    twoway__histogram_gen v [if] [in] [fweight] [, bin(#) | width(#) start(#) | discrete]
                            [density | fraction | frequency | percent]
                            [gen(heightvar xvar[, replace])] [display]

It draws nothing.  With `gen()` it writes the height of each bin and
its center into two new variables, in the first rows: one row for each
bin that holds an observation, none for an empty bin, as in Stata (tea
wrote a row of height 0 until v1.6.105).  `display` prints the line
above.  tea also leaves the seven results in `r()`; Stata's command, as
called in the comparison, leaves nothing there.

`histogram` takes no time-series operator, as in Stata (code 101):
`generate d = D.x` first.  The same holds for `kdensity` and for the
`histogram` and `kdensity` plots of `twoway` (from v1.6.106).  One variable is wanted: none is code 100,
two are 103, a string variable 109.

`kdensity` draws the kernel density of the sample over the bars, on
their scale (Epanechnikov kernel, the default width of the `kdensity`
command).  `addlabels` writes its height over each bar, and `gap(#)`
leaves that percent of each bin free between the bars.

`[fweight=w]` counts each row w times: `N`, the number of bins and the
heights are those of the data written out in full.  A weight that is
no whole number is an error (401); other kinds of weight are refused.

With `by(g)` there is a panel for each group (see by() below), and the
bins are those of the whole sample in every panel.

Not drawn, and named in a warning when asked for: `horizontal`,
`kdenopts()`, `normopts()`.

### kdensity

    kdensity v [if] [in] [fweight | aweight] [, kernel(name) bwidth(#) n(#)
               normal generate(newx newd) at(var) nograph] [options of twoway]

The kernel density estimate of a variable.  The kernels are Stata's,
under its names: `epanechnikov` (the default; Stata's has support
sqrt(5)), `epan2` (the textbook Epanechnikov), `biweight`, `cosine`,
`gaussian`, `parzen`, `rectangle`, `triangle`.  The width, when
`bwidth()` does not give it, is `0.9 m / n^(1/5)` with `m` the smaller
of the standard deviation and the interquartile range over 1.349.

The density is computed at `n()` points, 50 or the number of
observations if that is less, evenly spaced from the smallest value
less the width to the largest plus it.  `generate(newx newd)` keeps the
points and the density in two new variables (in the first `n()` rows).
`at(var)` computes it at the values of a variable instead, and
`generate(newd)` then keeps the density beside them.  `normal` adds the
normal density of the sample; `nograph` draws nothing.

Left in `r()`: `r(bwidth)`, `r(n)`, `r(kernel)`, and `r(scale)`, which
is one over the sum of the densities at the points (about the step
between two of them).

With no observation `kdensity` draws nothing and returns 0, as in
Stata; tea says so in a line.  With `generate()` and more points asked
for in `n()` than the data has rows, as many points are kept as there
are rows, with a note.

    kdensity wage, kernel(gaussian) normal
    kdensity wage, at(grid) generate(dens) nograph

## twoway — overlaid series

The Stata `twoway` grammar composes several series in one plot, each
with its own `if` filter and styling:

    twoway (TYPE y [y2 ...] x [if] [in], series-options) ... [if] [in] [, global-options]
    twoway TYPE y x [if] [in] [, options] || TYPE y x [, options] ...

where `TYPE` is `scatter`, `line`, `connected` (a line with a marker at
each point), `tsline`, `area` (the area between the line and `base(#)`,
0 unless given), `bar` (a bar at each x, `barwidth(#)` wide, 1 unless
given, from `base(#)`), `lowess`, `lfit` (the least-squares line) or
`qfit` (the least-squares parabola).  Two plots take one variable:
`histogram x` with the options of the `histogram` command for its bins
and scale, and `kdensity x` with `kernel()`, `bwidth()`, `n()` and
`range(lo hi)`:

    twoway (histogram wage, bin(20)) (kdensity wage, lcolor(cranberry))  `graph twoway ...` is the same
command.  Several y variables in one plot are several series.  `line`
and `connected` join their points in the order of the data unless
`sort` is given; a smooth and a fit are drawn in the order of x.

Series options:

- `lcolor()`, `mcolor()`, `color()`: Stata's color names (`navy`,
  `maroon`, `forest_green`, `cranberry`, `gs0` to `gs16`, ...) or a hex
  value;
- `lpattern(solid|dash|dot|shortdash|longdash|dash_dot)`,
  `lwidth(thin|medium|thick|...)`;
- `msymbol()`: `O` circle, `D` diamond, `T` triangle, `S` square, `X`,
  `+`, `p` point, small in lower case, hollow with an `h` (`Oh`, `Dh`),
  `i` for none; `msize(small|medium|large|...)`;
- `mlabel(strvar)`, `mlabcolor()`, `mlabposition(#)` (clock positions);
- `sort` for `line` and `connected`;
- for lowess `bwidth(#)` (default 0.8), `mean`, `adjust`;
- for `bar` and `area`: `color()` or `fcolor()` for the fill, `lcolor()`
  for the outline, `base(#)`, `barwidth(#)`;
- `yaxis(2)` puts the plot on a second y axis, at the right.

The range plots take two y variables and x:

    twoway (rarea lo hi year, color(gs12)) (line y year)     // a band, and the line in it
    twoway (rcap lo hi year) (scatter y year)                // spikes with caps
    twoway (rline lo hi year) | (rspike lo hi year) | (rbar lo hi year, barwidth(.5))

They take `color()`, `lcolor()`, `lpattern()`, `lwidth()`, `sort` and
`yaxis(2)`; weights are refused.

The names of options may be shortened as in Stata: `lw()`, `lp()`,
`lc()`, `mc()`, `ms()`, `ysc()`, `xsc()`, `yli()`, `xli()`, `yti()`,
`xti()`, `ti()`, `sub()`, `ylab()`, `xlab()`, `leg()`, `yax()`.  The
line patterns are `solid`, `dash`, `dot`, `dash_dot`, `shortdash`,
`shortdash_dot`, `longdash`, `longdash_dot` and `blank`; another name,
or a pattern given as a formula, is drawn solid and named in the
warning.

Options of the graph:

- `title()`, `subtitle()`, `xtitle()`, `ytitle()`, `note()`;
- `legend(off)`, `legend(order(1 "text" 2 "text"))` for the keys shown,
  their order and their text, `legend(label(2 "text"))` for one key,
  `legend(position(#))` for its place by the clock, `ring(0)` to put
  it inside the plot, `cols(#)` or `rows(#)` for its shape.  As in
  Stata the legend is outside the plot, under it, unless told
  otherwise: `position(12)` is above, `3` at the right, `9` at the
  left, and with `ring(0)` the same numbers are places inside the
  plot.  (Until v1.6.104 it was always inside, at the top left.)  A
  key's text is the variable's label, or its name if it has none;
- `yline()` and `xline()`: one or more values, with `lcolor()`,
  `lpattern()`, `lwidth()`; both can be given several times;
- `ylabel()` and `xlabel()`: a rule `a(step)b`, a list of values, or
  `#n` for about n ticks; then `format(%9.2f)` and `nogrid`;
- `yscale(range(lo hi))`, `xscale(range(lo hi))`; the range may be a
  list or a rule, `ysc(r(-.06(.01).06))`, and its ends count;
- for the second y axis: `ytitle("text", axis(2))`,
  `ylabel(..., axis(2))`, `yscale(range(lo hi) axis(2))`;
- `name(NAME[, replace])` and `saving(FILE[, replace])`.

As in Stata, an option of the graph given inside a plot (`xline()`,
a title, `ylabel()`) applies to the whole graph.  A legend is drawn
when there are several series, unless `legend(off)`.

A weight belongs to a plot, `twoway (scatter y x [aweight=w])
(lfit y x [aweight=w])`; after the last plot it is an error, as in
Stata (198).  The
size of a weighted marker is tea's own: its area is in proportion to
the weight, and the largest weight of the graph has a radius of 14
points.  Stata scales its markers otherwise, so the pictures differ in
the sizes, not in which marker is larger.  A weight on a plot that has
nothing to size or to fit -- `line`, `bar`, `area`, `tsline`, the range
plots -- is taken, as in Stata, and changes nothing; tea says so in a
note.  A row with a negative weight is left out of a scatter and of a
fit, with a warning.

### by(): a panel for each group

    scatter y x, by(g)
    twoway (scatter y x) (lfit y x), by(g1 g2, total cols(3) title("T"))
    histogram x, by(g)

`by(vars)` on `twoway`, `scatter`, `line`, `tsline` and `histogram`
draws the graph once for each group of the variables (up to four), in
a grid.  A panel's title is the value of its group, its value label if
it has one.  Every panel has the axes of all, so the panels can be
compared; `xrescale`, `yrescale` or `rescale` inside `by()` give each
its own.  The legend is drawn once, under the panels.

Inside `by()`: `total` adds a panel of all the rows; `rows(#)` or
`cols(#)` shape the grid (it is about square otherwise); `title()`,
`subtitle()` and `note()` are for the whole graph, where the same
options outside `by()` are for each panel; `legend(off)`.  The note
names the variables (`Graphs by ...`) unless `note()` gives another,
or none with `note("")`.  A row with no value for a by variable is in
no panel.  At most 36 panels are drawn.

`by()` on `kdensity`, `graph bar` and `graph box` is not drawn, and
named in the warning.

An option that changes what Stata draws and that tea does not draw
(`text()`, `caption()`, a second axis, `recast()`, a
log scale, the text of single ticks, a marker symbol it does not have,
...) is named in a warning, `not drawn by tea: ...`.  Only options for
the look of the frame, of which tea has one (`graphregion()`,
`plotregion()`, `scheme()`, `xsize()`, `ysize()`, `scale()`, margins),
are passed over.

`lowess` is locally weighted regression: tricube kernel, running-line
fit (option `mean` for a running mean), bandwidth as a fraction of the
sample, `adjust` rescaling the smooth to the mean of y.

Tick rules and plot range are separate, as in Stata: `ylabel(0(.5)2.5)`
fixes where the ticks sit, but the plot range always extends to cover
the data — a label rule never clips observations.

    twoway (line TFR year if ISO=="KOR", lcolor(blue)) ///
           (lowess TFR year if ISO=="KOR"), ///
           yline(2.1, lpattern(dot)) legend(off) name(korea, replace)

## graph box — grouped box plots

    graph box y [if] [in], over(v1[, subopts]) [over(v2[, subopts])]
        [noout] [title() note() name() saving()]

Boxes show the median and p25–p75 (Stata's percentile interpolation);
whiskers reach the adjacent values (most extreme observations within
1.5 IQR of the box); points beyond are drawn as outside values unless
`noout`.  With two `over()` levels the first varies fastest inside
bands formed by the second, Stata's layout.  Group names honor
attached value labels; `relabel(# "txt" ...)` renames positionally, and
`label(angle(#) labsize(vsmall|small|...|vlarge))` styles the tick
text.  Unknown *cosmetic* suboptions inside graphics options are
accepted and ignored (see COMPATIBILITY.md); structural errors — an
unknown plot type, a missing variable, a malformed series — still fail
loudly.

An option `graph box` does not draw (`ytitle()`, `by()`, ...) is named
in a warning, as for the other graphs.

## graph bar, graph hbar

    graph bar  [(stat)] yvars [(stat) yvars ...] [if], over(v1[, subopts]) [over(v2)]
               [asyvars] [stack] [percentages] [blabel(bar[, format(%fmt)])]
               [bar(#, color(c))] [title() subtitle() ytitle() note() legend()
                ylabel() yscale(range()) yline() name() saving()]
    graph hbar ...                    the same, the bars lying down

A bar for the statistic of each y variable in each category of
`over()`.  The statistic is `mean` unless another is named in
parentheses before the variables it is for: `median`, `p1` to `p99`,
`sd`, `sum`, `count`, `min`, `max`, `iqr`.  With no variable the bars
are the percent of the observations in each category, or their number
with `(count)`.  With two `over()` groups the percentages are of all
the observations, not of each group, as in Stata (checked there by
reading the bars of an exported graph, 2026-12-15).

    graph bar wage, over(region)
    graph bar (median) wage (p90) wage, over(sex) over(region)
    graph hbar (sum) sales, over(product) asyvars over(year) stack
    graph bar, over(region) blabel(bar, format(%4.1f))

The first `over()` varies fastest, inside bands formed by the second,
as for `graph box`; group names follow value labels, and
`relabel()` and `label(angle())` inside `over()` work as there.
Several y variables are bars of different colors with a legend under
the plot.  With one variable, `asyvars` colors the bars by the first
`over()` instead.  `stack` puts the colors on top of each other;
`percentages` turns each group of bars into shares of its sum.
`blabel(bar)` writes each bar's value at its end.  `bar(2, color(navy))`
colors the second series; `legend(label(2 "text"))` names it.

The axis of the values starts at 0.  Percentiles are those of
`summarize, detail`.  Weights and `by()` are not taken; an option that
is not drawn (`exclude0`, `bargap()`, ...) is named in the warning.

## Named graphs and graph combine

`name(NAME[, replace])` stores the finished graph in an in-session
registry *and* writes `NAME.svg` in the working directory (a deliberate
deviation from Stata, where graphs live only in memory: on a CLI the
file is the artifact, and in the browser each write feeds the Plots
panel).  Reusing a name without `replace` is error 110.

    graph combine N1 N2 ... [, cols(#) rows(#) title() note() name() saving()]

composes stored graphs in a grid — panels nest as scaled SVG, so the
result stays a crisp vector.  `graph dir` lists the registry;
`graph drop NAME|_all` clears it.

    graph save u_l, replace               // Stata: u_l.gph
    graph combine u_l.gph u_r.gph, rows(1)

Stata's `graph save` writes a file in a format of its own, `.gph`,
which tea neither writes nor reads.  tea keeps the graph under the name
of the file and writes `u_l.svg`, with a note; `graph combine` then
finds `u_l.gph` under that name.  A do-file that saves its panels and
combines them runs as it stands, within one session.

`graph export FILE.svg` writes the graph, and `FILE.png` does through
`rsvg-convert` or `inkscape`.  For any other format (`.emf`, `.pdf`,
`.eps`, `.wmf`, `.tif`) tea writes `FILE.svg` and a warning says so.
(Until v1.6.104 that was an error.)

A worked example on bundled data:

    sysuse grunfeld
    scatter invest value, title("Investment vs firm value") ///
        xtitle("Market value") ytitle("Gross investment") saving(grun.svg)

SVG drops directly into LaTeX documents (via the `svg` package, or one
`rsvg-convert` step to PDF).

# Bundled practice datasets (`sysuse`)

Every bundled dataset carries variable labels (`describe` after any
`sysuse` shows them; the WEO extract's 145 indicators are labeled from
the IMF subject descriptions).  The label tables live beside the CSVs
as `data/NAME.lbl` and are embedded at generation time.

Six datasets are embedded inside the binary itself — no files to
install, no network, identical in the browser edition:

    . sysuse dir
      grunfeld  Grunfeld (1958) investment panel: 10 US firms x 1935-1954 (xtreg, hausman)
      airline   Box-Jenkins airline passengers, monthly 1949-1960 (tsset, arima)
      longley   Longley (1967) US macro, 16 obs: famously ill-conditioned (regress)
      nmes1988  Deb-Trivedi (1997) medical care demand, 4406 persons 66+ (poisson, logit)
      pwt       Penn World Table 10.0 sample: 22 countries x 1950-2019, CC BY 4.0 (growth)
      weo       IMF World Economic Outlook, October 2026: 197 countries + 13 aggregates, 145 indicators

Load one with `sysuse NAME[, clear]` — the same unsaved-data guard as
`use` applies.

## The WEO database

`weo` is the complete published IMF World Economic Outlook database,
October 2026 vintage, as a long panel: `country iso year aggregate` plus
one variable per WEO subject code, lowercased.  The codes are the IMF's
own unambiguous names — `ngdp_rpch` is real GDP growth, `pcpipch` CPI
inflation (period average), `lur` the unemployment rate, `bca_ngdpd`
the current account in percent of GDP, `ggxwdg_ngdp` general government
gross debt in percent of GDP, and so on.  The full code → descriptor →
units table ships as `data/weo_codes.txt`.

World and regional groups (World, Advanced Economies, G7, Euro Area,
EU, Emerging Market and Developing Economies, regional aggregates)
carry `aggregate==1`; countries carry `aggregate==0`:

    sysuse weo
    keep if aggregate==0            // the 197-country panel
    xtset iso year
    xtreg ngdp_rpch ggxwdg_ngdp if year<=2025, fe

    sysuse weo, clear
    keep if aggregate==1            // the 13 groups
    line ngdp_rpch year if iso=="G001", sort title("World real GDP growth")

101 of the 145 subject codes are published for groups only and are
empty on country rows — faithful to how the IMF publishes the database.
Years through 2031 are the projections *as published in this vintage*:
the bundled copy is a practice snapshot, not a live data service.  Cite
as *IMF, World Economic Outlook Database, October 2026*.

## The other six

**grunfeld** is the canonical panel-methods teaching dataset; `xtreg
invest value capital, fe` reproduces the textbook estimates (0.110,
0.310).  **airline** is the Box–Jenkins monthly series every ARIMA text
uses.  **nile** is the annual flow of the Nile at Aswan, 1871–1970 —
the Durbin–Koopman example for `ucm`.  **longley** is the famously ill-conditioned regression used to
certify least-squares implementations — `regress employed gnpdeflator
gnp unemployed armedforces population year` reproduces the certified
solution.  **nmes1988** is Deb and Trivedi's (1997, *JAE*) medical-care
demand microdata: physician-visit counts, health status, insurance and
income for 4,406 persons 66+ — real material for `poisson` and `logit`.
**pwt** is a Penn World Table 10.0 sample (CC BY 4.0) for growth
regressions.

Provenance, licenses, and citations for all seven are in
`data/SOURCES.md`.  To refresh the embedded data (for example a newer
WEO vintage): run `tools/curate_weo.py` on the new download, then
`tools/gen_sysdata.py`, and rebuild — the curator auto-detects both the
classic bulk-file and the data-portal export formats.

# The browser edition

The WebAssembly build at <https://micomrkaic.github.io/tea/> is the
same program compiled for the browser: same commands, same estimators,
same bundled data, same output to the last byte — the full regression
suite runs inside the browser build and passes identically.  Nothing
you load or type leaves your machine; there is no server side.

Practical differences from the native binary:

- **Files** live in an in-browser filesystem.  The *Upload data file*
  button places files where `use` / `import delimited` can see them;
  *Download workspace files* retrieves anything you `save` or `export`.
- **Plots** render in the panel beside the terminal instead of opening
  an OS viewer.
- **`shell`** is unavailable (browsers have no processes) and fails
  with a clear message.
- The terminal offers the same readline-style editing and Tab
  completion as the native REPL.

The first visit downloads about 2 MB (compressed); the browser caches
it afterwards.  The browser edition is a demonstration and practice
channel — for production work, build the native binary.

# Backend-independent output

`tea` promises that **the same do-file prints byte-identical output on
every machine, operating system, CPU, and BLAS library**.  For
well-posed computations this is automatic — results agree to displayed
precision everywhere.  The danger zone is *mathematical zeros*: the
residual sum of squares of a perfect fit, or the standard error of an
exactly-determined coefficient, which different numerical backends
render as different sub-epsilon noise (`5.9e-29` on one machine,
`4.1e-29` on another), occasionally flipping what gets printed
entirely (an SE of `0` versus `1e-16` turns `t = 0.00, p = 1.000` into
`t = 1e+16, p = 0.000`).

`tea` therefore snaps such quantities to exactly zero when they fall
below tight *relative* tolerances: residual SS under 1e-12 of total SS,
and the consequences that follow — residual vectors, standard errors,
coefficients under 1e-8 of the largest in an exact fit, `sigma_u` when
panel intercepts are identical, and the `hausman` difference matrix at
machine precision.  A perfect fit reports `F = inf`, `p = 0.0000`,
deterministically.  **Normal estimation results are untouched to the
last bit** — the thresholds fire only on genuine degeneracy, and a
quantity that is merely small (rather than a mathematical zero) is
left alone by the relative tests.

This is verified, not asserted: the regression suite passes
byte-identically under native gcc + OpenBLAS (release and sanitizer
builds) and under WebAssembly clang + reference BLAS + musl — two
maximally different numerical stacks.  The tradeoff, stated plainly:
raw sub-epsilon values in degenerate fits are not displayed.  The
reasoning is documented in the README's "Semantics decisions" and in
this manual so users of published results can account for it.


# Escape hatches: when to leave `tea`

`tea` is excellent at the data-prep-to-quick-estimate loop, but many
things are out of scope. The escape pattern is:

1.  Do data prep in `tea`.

2.  `export delimited` to CSV.

3.  `shell python myscript.py` (or R, or anything).

4.  `import delimited` the results back.

## When to escape

<div class="center">

| What you need              | Where to go                                     |
|:---------------------------|:------------------------------------------------|
| Plots beyond the Graphics chapter | Python’s `matplotlib`, R’s `ggplot2`, `gnuplot` |
| GARCH / EGARCH / TGARCH    | Python `arch`, R `rugarch`                      |
| Bayesian inference         | PyMC, Stan (`rstan`, `cmdstanpy`)               |
| Mixed-effects models       | R’s `lme4`, Python `statsmodels.MixedLM`        |
| Survival analysis          | R’s `survival`, Python `lifelines`              |
| VECM estimation            | R’s `urca`, `vars`                              |
| Machine learning           | `scikit-learn`, `xgboost`, `lightgbm`           |
| Network / graph models     | `networkx`, R `igraph`                          |
| Spatial econometrics       | R’s `spdep`, Python’s `pysal`                   |

</div>

## A bridge example

    * Estimate panel FE in tea, then use Python for a residuals plot
    xtset country year
    xtreg gdp_growth L.gdp_growth inflation, fe
    predict resid, e

    * Export for plotting
    keep country year resid
    export delimited "resid.csv", replace

    * Hand off to Python (assuming plot_residuals.py exists)
    shell python plot_residuals.py resid.csv resid_plot.png

# Known limitations

These are not bugs in the strict sense — they’re scope decisions that
we may revisit based on testing.

## Data and metadata

- **`.dta` round-trip does not preserve `xtset` state.** After
  `save mydata.dta` then `use mydata.dta`, the panel/time variable
  assignment is lost. Workaround: re-run `xtset country year` after
  `use`. This is the standard Stata-do-file convention anyway.

- **Variable name length cap of 32 characters.** Factor-variable
  interaction names like `2010.year#1985.country#c.gdp` (28 chars) fit;
  longer 3-way interactions truncate.

## Econometric estimators

- **ARIMA is exact ML** (state-space engine, since v1.6.37); standard
  errors are OPG by default, OIM with `vce(oim)`.

- **ARIMA MA standard errors** have a 1–5% precision loss from the
  numerical-Hessian computation. Point estimates are unaffected.

- **`xtreg, be` uses straight OLS** on panel means. Stata’s default
  applies a slight variance correction for unbalanced panels
  (down-weighting groups with few observations). Differences appear only
  on unbalanced panels and only in the SEs (point estimates are
  identical).

- **`xtabond` is difference GMM only** (v1.6.42): `lags(1)`,
  no system GMM (`xtdpdsys`); the AR tests are staged.  Two-step
  robust standard errors carry Windmeijer's correction from v1.6.105.

- **VAR yes, VECM no.** `var`/`vargranger`/`irf`/`lpirf` and the
  Johansen rank test (`vecrank`) are implemented; full VECM
  estimation still means escaping to R.

## Factor variables

- **No composition with TS operators.** Tokens like `i.country#c.L.gdp`
  are not parsed. Workaround: pre-compute the lag with
  `gen L1_gdp = L.gdp` and use `c.L1_gdp`.

- **`i.var` requires numeric var.** Use `encode` on string identifiers.

- **Cell-count cap of 10 000.** Larger factor expansions are blocked.

## Programming

- **No `program define`, no `syntax` parser, no Mata.** You can write
  loops and use macros, but you cannot define new commands.

## Graphics

`scatter`, `line`, `tsline`, `histogram`, `kdensity`, multi-series
`twoway` (lowess, fitted lines, bars, areas, range plots, a second y
axis), `by()` panels,
`graph bar` and `graph hbar`, `graph box` with two-level `over()`, and
`graph combine` cover the everyday cases (see the Graphics chapter).
There are no pie or dot charts and no graph editor;
for figures beyond
these, `export delimited` and pipe to Python / R / gnuplot.

# Reporting bugs

If you find a bug:

1.  Distill it into a small reproducer — a do-file plus a small input
    file is ideal. If the input data is sensitive, replace it with
    `set seed N; gen x = rnormal()` or similar synthetic.

2.  Note your `tea --version`, OS, and compiler version.

3.  Open an issue at <https://github.com/micomrkaic/tea/issues>.

What counts as a bug:

- Wrong numerical answer (with hand-calculated expected value).

- Crash, segfault, or hang on input that should work.

- Different behavior from documented Stata semantics (when not in the
  “known limitations” list above).

What does not count as a bug:

- Missing feature (those go on the feature-request list).

- Disagreement with Stata’s exact numerical output to many decimal
  places (small differences arise from BLAS vendor variation and are not
  correctness issues).

- Things listed in the "Known limitations" chapter.

# Function reference

Functions available in any expression context (`generate`, `replace`,
`if` clauses, `display`, …). Each entry shows the signature and a
one-line description. In all cases: a missing argument propagates to a
missing result, unless otherwise stated.

## Arithmetic and rounding

<div class="center">

| Signature          | Returns                                        |
|:-------------------|:-----------------------------------------------|
| `abs(x)`           | $|x|$                                          |
| `int(x)`           | truncate toward zero                           |
| `floor(x)`         | largest integer $\le x$                        |
| `ceil(x)`          | smallest integer $\ge x$                       |
| `round(x)`         | round to nearest integer (half away from zero) |
| `round(x, unit)`   | round to nearest multiple of `unit`            |
| `sign(x)`          | $-1$ / $0$ / $+1$                              |
| `mod(x, y)`        | $x \bmod y$, same sign as $x$                  |
| `min(x, y, …)`     | minimum of arguments (missing skipped)         |
| `max(x, y, …)`     | maximum of arguments (missing skipped)         |
| `cond(test, a, b)` | `a` if `test` is true, else `b`                |

</div>

## Exponential and logarithm

<div class="center">

| Signature  | Returns                           |
|:-----------|:----------------------------------|
| `exp(x)`   | $e^x$                             |
| `ln(x)`    | natural log; missing if $x \le 0$ |
| `log(x)`   | alias for `ln`                    |
| `log10(x)` | base-10 log; missing if $x \le 0$ |
| `sqrt(x)`  | $\sqrt{x}$; missing if $x < 0$    |

</div>

## Trigonometric and hyperbolic

<div class="center">

| Signature                       | Returns                      |
|:--------------------------------|:-----------------------------|
| `sin(x)`, `cos(x)`, `tan(x)`    | radians                      |
| `asin(x)`, `acos(x)`            | inverse trig; range checked  |
| `atan(x)`                       | inverse tangent              |
| `atan2(y, x)`                   | two-argument inverse tangent |
| `sinh(x)`, `cosh(x)`, `tanh(x)` | hyperbolic                   |

</div>

## Probability distributions

<div class="center">

| Signature              | Returns                                  |
|:-----------------------|:-----------------------------------------|
| `normal(z)`            | standard-normal CDF $\Phi(z)$            |
| `normalden(z)`         | standard-normal PDF $\phi(z)$            |
| `normalden(z, mu, sd)` | normal PDF with mean and SD              |
| `lnnormal(z)`          | $\log \Phi(z)$, stable in the lower tail |
| `lnnormalden(z)`       | $\log \phi(z)$, stable in extremes       |
| `invnormal(p)`         | inverse CDF $\Phi^{-1}(p)$               |
| `ttail(df, t)`         | upper-tail Student-$t$: $P(T > t)$       |
| `invttail(df, p)`      | inverse: $t$ such that $P(T > t) = p$    |
| `F(df1, df2, F)`       | lower-tail $F$ CDF                       |
| `Ftail(df1, df2, F)`   | upper-tail $F$: $P(F > f)$               |
| `chi2(df, x)`          | lower-tail $\chi^2$ CDF                  |
| `chi2tail(df, x)`      | upper-tail $\chi^2$: $P(X > x)$          |

</div>

## Random number generation

Reproducible from `set seed N`. See
the "Random numbers and Monte Carlo" chapter.

<div class="center">

| Signature         | Returns                           |
|:------------------|:----------------------------------|
| `runiform()`      | uniform $[0, 1)$                  |
| `rnormal()`       | standard normal                   |
| `rnormal(mu)`     | normal with mean `mu`, sd 1       |
| `rnormal(mu, sd)` | normal with mean `mu` and SD `sd` |

</div>

## Missing-value tests and ranges

<div class="center">

| Signature              | Returns                                  |
|:-----------------------|:-----------------------------------------|
| `missing(x)`           | 1 if `x` is any missing code, else 0     |
| `inrange(x, lo, hi)`   | 1 if $\mathtt{lo} \le x \le \mathtt{hi}$ |
| `inlist(x, v1, v2, …)` | 1 if `x` equals any of `v1`, `v2`, …     |

</div>

## String construction and inspection

<div class="center">

| Signature                | Returns                                      |
|:-------------------------|:---------------------------------------------|
| `strlen(s)`, `length(s)` | character count of `s`                       |
| `substr(s, start, len)`  | substring; `start` is 1-based; `-1` for last |
| `strpos(s, sub)`         | 1-based index of `sub` in `s`, 0 if absent   |
| `strrpos(s, sub)`        | like `strpos` but search from the right      |
| `word(s, n)`             | the $n$th whitespace-separated word          |
| `wordcount(s)`           | number of whitespace-separated words         |
| `abbrev(s, n)`           | abbreviate `s` to width `n`                  |
| `char(n)`                | single-character string for ASCII code `n`   |
| `fileread(f)`            | the file `f` as one string                   |
| `fileexists(f)`          | 1 if the file `f` can be read, else 0        |

</div>

## String transformation

<div class="center">

| Signature                   | Returns                                        |
|:----------------------------|:-----------------------------------------------|
| `strupper(s)`, `upper(s)`   | uppercase                                      |
| `strlower(s)`, `lower(s)`   | lowercase                                      |
| `strproper(s)`, `proper(s)` | title case (first letter of each word)         |
| `strtrim(s)`, `trim(s)`     | strip leading and trailing whitespace          |
| `strtoname(s)`              | make a valid variable name: invalid chars to `_`, leading digit gets `_` prefix (`"CC.EST"` -> `CC_EST`) |
| `ltrim(s)`, `rtrim(s)`      | strip leading / trailing whitespace            |
| `itrim(s)`                  | collapse internal whitespace runs to one space |
| `strreverse(s)`             | reverse character order                        |
| `subinstr(s, from, to)`     | replace all occurrences of `from` with `to`    |
| `subinstr(s, from, to, n)`  | replace at most `n` occurrences                |
| `subinword(s, from, to)`    | replace whole-word matches only                |
| `strmatch(s, pattern)`      | glob-style match (`*`, `?`); 1 / 0             |

</div>

## Regular expressions (POSIX extended)

<div class="center">

| Signature              | Returns                                                          |
|:-----------------------|:-----------------------------------------------------------------|
| `regexm(s, pat)`       | 1 if `pat` matches anywhere in `s`, else 0; populates `regexs()` |
| `regexs(n)`            | $n$th captured group from last `regexm` (0 = full match)         |
| `regexr(s, pat, repl)` | replace first match in `s`; `repl` may use `\1` … `\9`           |

</div>

## Numeric $\leftrightarrow$ string conversion

<div class="center">

| Signature                           | Returns                                  |
|:------------------------------------|:-----------------------------------------|
| `string(x)`                         | default decimal string                   |
| `string(x, fmt)`                    | format `x` with the given Stata format   |
| `strofreal(x)`, `strofreal(x, fmt)` | alias for `string`                       |
| `real(s)`                           | parse `s` as numeric; missing on failure |

</div>

## Calendar: building dates

<div class="center">

| Signature               | Returns                                                      |
|:------------------------|:-------------------------------------------------------------|
| `mdy(month, day, year)` | daily date (%td) for (month, day, year)                      |
| `ym(year, month)`       | monthly date (%tm)                                           |
| `yq(year, quarter)`     | quarterly date (%tq)                                         |
| `yh(year, half)`        | half-yearly date (%th)                                       |
| `yw(year, week)`        | weekly date (%tw)                                            |
| `date(s, fmt)`          | parse string `s` per `fmt` (`"YMD"`, `"DMY"`, `"MDY"`, etc.); `daily()` is the Stata alias |
| `quarterly(s, "YQ")`    | parse "2020-Q3" to a quarterly date; likewise `monthly(s,"YM")`, `halfyearly(s,"YH")`, `weekly(s,"YW")`, `yearly(s,"Y")`.  Out-of-range periods give missing |

</div>

## Calendar: extracting components from a daily date

<div class="center">

| Signature     | Returns                        |
|:--------------|:-------------------------------|
| `year(d)`     | calendar year                  |
| `month(d)`    | month, 1–12                    |
| `day(d)`      | day of month, 1–31             |
| `quarter(d)`  | quarter, 1–4                   |
| `halfyear(d)` | half-year, 1 or 2              |
| `week(d)`     | ISO week number                |
| `dow(d)`      | day of week, 0 (Sun) – 6 (Sat) |
| `doy(d)`      | day of year, 1–366             |

</div>

## Calendar: converting between frequencies

<div class="center">

| Signature                    | Returns                                      |
|:-----------------------------|:---------------------------------------------|
| `mofd(d)`                    | monthly date corresponding to daily date `d` |
| `dofm(m)`                    | first day of month `m` (as daily)            |
| `qofd(d)`                    | quarterly index of daily `d`                 |
| `dofq(q)`                    | first day of quarter `q`                     |
| `hofd(d)`                    | half-year index of daily `d`                 |
| `dofh(h)`                    | first day of half-year `h`                   |
| `wofd(d)`                    | weekly index of daily `d`                    |
| `ty(y)`                      | year-as-yearly-date (just $y$, for display)  |
| `dofy(y)`                    | first day of year `y`                        |
| `tm`, `tq`, `tw`, `th`, `td` | identity converters used for format-tagging  |

</div>

## Special: running and time-series-context

<div class="center">

| Signature            | Returns                                      |
|:---------------------|:---------------------------------------------|
| `sum(x)`             | running cumulative sum (resets per by-group) |
| `_n`                 | current observation index (1-based)          |
| `_N`                 | total observation count in current scope     |
| `x[_n-1]`, `x[_n+1]` | lag / lead within current sort order         |
| `x[1]`, `x[_N]`      | first / last observation of current scope    |

</div>

# egen function reference

Functions usable as `egen newvar = func(...)`; see the `egen` part of the Data-management chapter.

## Group-wise aggregators

When combined with `by(grouplist)`, these compute one value per group
and broadcast that value back to every row in the group. Without `by()`,
they collapse to a single scalar broadcast everywhere.

<div class="center">

| Signature                | Returns                                           |
|:-------------------------|:--------------------------------------------------|
| `mean(exp)`              | arithmetic mean                                   |
| `sum(exp)`, `total(exp)` | sum (missing values skipped)                      |
| `count(exp)`             | number of non-missing observations                |
| `min(exp)`, `max(exp)`   | extrema                                           |
| `sd(exp)`                | sample standard deviation, $n-1$ denominator      |
| `var(exp)`               | sample variance                                   |
| `median(exp)`            | 50th percentile (linear interpolation)            |
| `iqr(exp)`               | interquartile range, 75th $-$ 25th                |
| `pc(exp)`                | percentile; option `p(N)` sets which (default 50) |

</div>

## Position and identity

<div class="center">

| Signature        | Returns                                                 |
|:-----------------|:--------------------------------------------------------|
| `rank(exp)`      | 1-based rank within group; ties handled by mean rank    |
| `group(varlist)` | 1…K integer ID per unique combination of `varlist`      |
| `tag(varlist)`   | 1 on the first row of each `varlist` group, 0 otherwise |

</div>

## Row-wise aggregators (across columns of a single row)

These ignore `by()` (the row is the unit).

<div class="center">

| Signature             | Returns                             |
|:----------------------|:------------------------------------|
| `rowtotal(varlist)`   | sum across columns; missing skipped |
| `rowmean(varlist)`    | mean across columns                 |
| `rowmin(varlist)`     | minimum across columns              |
| `rowmax(varlist)`     | maximum across columns              |
| `rowsd(varlist)`      | sample SD across columns            |
| `rowmiss(varlist)`    | count of missing cells in the row   |
| `rownonmiss(varlist)` | count of non-missing cells          |

</div>

# Summarize / tabstat statistics keywords

Available with `tabstat varlist, statistics(...)`, and many also as
percentile selectors after `summarize, detail`.

<div class="center">

| Keyword                         | Meaning                            |
|:--------------------------------|:-----------------------------------|
| `n`                             | non-missing count                  |
| `mean`                          | arithmetic mean                    |
| `sum`                           | total                              |
| `sd`                            | standard deviation (sample, $n-1$) |
| `variance`                      | variance                           |
| `min`, `max`                    | extrema                            |
| `range`                         | `max - min`                        |
| `median`                        | 50th percentile                    |
| `p1`, `p5`, `p10`, `p25`, `p50` | percentiles                        |
| `p75`, `p90`, `p95`, `p99`      | percentiles                        |
| `iqr`                           | 75th $-$ 25th percentile           |
| `skewness`, `kurtosis`          | after `summarize, detail`          |

</div>

# Stata cheat sheet

A quick reference for Stata users adapting to `tea`.

## Follows Stata's conventions

- Syntax: `[prefix:] command [varlist] [if] [in] [weight] [, options]`

- Missing-value algebra, including `if x > 5` including missing

- Macros: `` `local' `` and `$global`, `r()` and `e()` returns

- `by:`, `bysort:`, the `[_n-1]` subscript, `_N`

- Value labels: `label define / values / list`

- Factor variables (`i.`, `c.`, `ib<n>.`, `#`, `##`)

- Time-series operators (`L. F. D. S.`)

## Tea-specific differences

- `m:m` merge is rejected with an explanatory message.

- `xtreg, be` uses simple OLS on panel means.

- `arima` is exact ML (v1.6.37+); SEs are OPG, or OIM with `vce(oim)`.

- `i.country#c.L.gdp` doesn’t parse; pre-compute the lag.

- Graphs are SVG files, not `.gph`.  `graph export name.svg` writes the
  last graph.  `graph export name.png` makes a PNG from it by calling
  `rsvg-convert` or `inkscape`, whichever is installed (`width(#)` and
  `height(#)` give the size in pixels).  With neither installed (Debian
  and Ubuntu: `apt install librsvg2-bin`), and in the browser edition,
  which can call no program, the graph is written as `name.svg` instead
  and a warning says so.  For any other format (`name.pdf`, `name.emf`)
  `name.svg` is written too, with a warning (an error until v1.6.104).

- `program define`, `syntax`, and Mata are absent.

## Stata commands that don’t exist in tea

- Data management: `cross`, `stack`, `xpose`.
  Programming: matrix expressions beyond a matrix times or divided by
  a number.

- GMM beyond `xtabond`: `gmm`, `xtdpd`, `xtdpdsys`.

- Time series: `vec` (rank via `vecrank` only), `dfgls`, `xcorr`,
  `wntestq`, `arch`.

- Survival: `stcox`, `streg`, `stset`.

- Mixed: `mixed`, `xtmixed`, `meqrlogit`.

- Bayesian: `bayes:`, `bayesmh`.

- Multivariate: `mvreg`, `factor`, `pca`.

- Multiple imputation: `mi`.

For each of these, see the "Escape hatches" chapter for the recommended external tool.
# Command reference

*Generated from the tea binary by `tools/gen_cmdref.sh` — this text is
exactly what `help CMD` prints at the prompt, and regenerating it after
any change keeps the manual and the implementation in agreement.*

## `twoway`

```
  twoway (TYPE y [y2 ..] x [if] [in], opts) ... [if] [in] [, gopts]  overlay plot
      TYPE: scatter line connected area bar lowess lfit qfit; of one variable: (histogram x) (kdensity x);
            a range, (TYPE lower upper x): rarea rline rcap rspike rbar
      also  twoway TYPE y x || TYPE y x, gopts  and  graph twoway ...
      by(vars[, total rows(#) cols(#) title() note() rescale]): a panel for each group, on the axes of all
      several y variables are several series; line and connected join points in data order unless sort
      per-series: sort lcolor() mcolor() lpattern() lwidth() msymbol() msize() mlabel(var) mlabposition(#) bwidth() mean adjust
                  yaxis(2): on a second y axis, at the right
      global: title() subtitle() xtitle() ytitle() note()
              legend(off | order(1 "text" ..) label(# "text") position(#) ring(0) cols(#) rows(#)): under the plot unless
                  position() says where by the clock; ring(0) puts it inside the plot
              yline(#..,..) xline(#..,..) yscale(range()) xscale(range()) ylabel(a(s)b | list | #n, format() nogrid) xlabel(..)
              ytitle("text", axis(2)) ylabel(.., axis(2)) yscale(range() axis(2)): the second y axis
              name(N[,replace]) saving(FILE[,replace]);  an option tea does not draw is named in a warning
      names of options may be shortened as in Stata: lw() lp() lc() mc() ms() ysc() xsc() yli() xli() yti() xti() ti() leg()
```

## `graph`

```
  graph bar|hbar [(stat)] yvars [if], over(v[,sub]) [over(v2)] [asyvars stack percentages blabel(bar) bar(#,color())]
            bars of a statistic by category; stat: mean median p# sd sum count min max iqr; no yvars: percent of rows
      graph box y [if], over(v[,sub]) [over(v2)] [noout] ...   grouped box plots
      graph twoway ...                                            the same as twoway
      graph combine N1 N2 ... [, cols(#) title() note() name()]   compose named graphs
      graph save FILE [, replace]                                 keep the graph under the name FILE and write FILE.svg
            (tea has no .gph format; graph combine FILE.gph finds the graph kept under FILE)
      graph dir | graph drop NAME|_all                            registry
      graph export FILE.svg|FILE.png [, replace name(NAME) width(#) height(#)]   write the last graph (or NAME);
            a PNG is made by rsvg-convert or inkscape; with neither installed, FILE.svg is written and a warning says so;
            for another format (emf, pdf, eps) FILE.svg is written and a warning says so
```

## `scatter`

```
  scatter yvar [yvar2 ...] xvar [if] [in] [, the options of twoway, noview]
      a twoway graph of one plot (see: help twoway), each y variable a series;
      style options take one value for each: mcolor(navy maroon) msymbol(O D)
      more plots follow after ||:  scatter y x || lfit y x || qfit y x, lpattern(dash)
      [aweight=w] sizes the markers (also fweight, pweight), on tea's own scale: the area in proportion
      to the weight, the largest a radius of 14; lfit and qfit with weights are the weighted fits
      by(vars): a panel for each group (see: help twoway)
      an option tea does not draw (text(), caption(), ...) is named in a warning
      e.g.  scatter gdp_growth inflation if year>2000, title("Growth vs inflation")
```

## `line`

```
  line yvar [yvar2 ...] xvar [if] [in] [, sort, the options of twoway, noview]
      a twoway graph of lines (see: help twoway), each y variable a line;
      the points are joined in the order of the data (sort orders them by x)
      lcolor(navy maroon) lpattern(solid dash) lwidth(thick): one value for each line
      time-series operators: line D.gdp year
      e.g.  line gdp year if country=="US", sort
```

## `tsline`

```
  tsline yvar [yvar2 ...] [if] [in] [, the options of twoway, noview]
      line against the time variable declared by tsset; dates on the axis are written as dates
      e.g.  tsline gdp consumption, lpattern(solid dash) ttitle("")
```

## `histogram`

```
  histogram var [if] [in] [fweight] [, bin(#) | width(#) start(#) | discrete]
          [density | fraction | frequency | percent] [normal] [kdensity] [addlabels] [gap(#)]
          [color() lcolor()] [by(vars)] [the options of twoway]
      the bins are Stata's: min(sqrt(N), 10*log10(N)) of them, rounded down, from the smallest value;
      discrete: one bar for each value; normal: the normal density over the bars
      r(N) r(bin) r(width) r(start) r(min) r(max) r(area); an option not drawn (horizontal) is named
      no time-series operator, as in Stata; the bins as numbers: twoway__histogram_gen
      e.g.  histogram wage, bin(30) frequency normal
```

## `twoway__histogram_gen`

```
  twoway__histogram_gen var [if] [in] [fweight] [, bin(#) | width(#) start(#) | discrete]
          [density | fraction | frequency | percent] [gen(heightvar xvar[, replace])] [display]
      the bins of a histogram as numbers (Stata's command of this name): the heights and the centers of the bins
      in two new variables; r(N) r(bin) r(width) r(start) r(min) r(max) r(area); display prints (bin=, start=, width=)
      e.g.  twoway__histogram_gen wage, bin(20) frequency gen(h x)
```

## `kdensity`

```
  kdensity var [if] [in] [fweight | aweight] [, kernel(name) bwidth(#) n(#) normal
          generate(newx newd) at(var) nograph] [the options of twoway]
      kernel density; kernels: epanechnikov (default) epan2 biweight cosine gaussian parzen rectangle triangle
      the width, when not given, is 0.9*min(sd, IQR/1.349)/n^(1/5); n(50) points
      generate(x d) keeps the points and the density; at(var) gives the points, generate(d) their density
      r(bwidth) r(n) r(kernel) r(scale): one over the sum of the densities at the points
      e.g.  kdensity wage, kernel(gaussian) normal
```

## `generate`

```
  generate [type] newvar = exp [if] [in]      create a new variable
      e.g.  gen logy = log(income) if year >= 2000
```

## `replace`

```
  replace var = exp [if] [in]                  modify existing variable
      e.g.  replace income = . if income < 0
```

## `egen`

```
  egen newvar = fn(args) [if] [in] [, by(varlist)]   extended generate (mean/total/median/pctile/group/...)
      e.g.  egen meanY = mean(y), by(country)
```

## `list`

```
  list [varlist] [if] [in] [, noobs clean noheader]   print observations
      e.g.  list country year gdp if year>2020 in 1/10
            (separator(#), sepby(), abbreviate(#), table, divider: accepted, change nothing)
```

## `summarize`

```
  summarize [varlist] [if] [in] [weight] [, detail]      N/mean/sd/min/max; sets r()
      e.g.  summarize gdp_growth, detail
```

## `tabstat`

```
  tabstat varlist [if] [in], statistics(stat ...) [by(var)] [columns(stat|var)] [format(%9.2f)]
      by() groups show value labels when attached; format() styles every cell incl. Total
      stats: mean sd var cv min max range sum count median p1-p99 iqr
      e.g.  tabstat gdp pop, stats(mean sd p25 p50 p75) by(region)
```

## `count`

```
  count [if] [in] [fw=]                        count matching observations
```

## `ipolate`

```
  ipolate YVAR XVAR [if] [in], generate(NEW) [epolate]
      linear interpolation of YVAR on XVAR into NEW; epolate also extrapolates;
      by GROUP: ipolate ... interpolates within each group
```

## `describe`

```
  describe [varlist] [, short]                 show variables, types, formats
```

## `drop`

```
  drop varlist | if exp | in range             remove vars or observations
      e.g.  drop if gdp == .   |   drop tempvar1 tempvar2
```

## `keep`

```
  keep varlist | if exp | in range             complement of drop
      e.g.  keep country year gdp
```

## `rename`

```
  rename oldname newname                       rename a variable
      e.g.  rename _C* C*   (wildcard rename: strip leading underscore)
```

## `order`

```
  order varlist                                reorder variables (listed ones go first)
      e.g.  order country year
```

## `aorder`

```
  aorder [varlist]                             alphabetize variable order
```

## `label`

```
  label variable v "text"                      attach a description to a variable
    label define lblname # "text" # "text" [, add|modify|replace]   define a value-label set
          (a set that exists needs one of the three options)
    label values varlist lblname             attach value labels to variables
```

## `format`

```
  format varlist %fmt | format %fmt varlist    set display format
      e.g.  format date %td   |   format gdp pop* %12.2f
```

## `sort`

```
  sort varlist                                 ascending stable sort
      e.g.  sort country year
```

## `gsort`

```
  gsort [+-]var [+-]var ...                    sort with per-key direction
      e.g.  gsort -gdp +country  (gdp desc, then country asc)
```

## `tabulate`

```
  tabulate var [if] [in] [weight] [, missing sort nolabel generate(stub)]   one-way table
tabulate row col [if] [in] [weight] [, chi2 lrchi2 V row column cell nofreq missing]   two-way table
      e.g.  tabulate region if year == 2020
            tabulate region urban, chi2 row
```

## `tab1`

```
  tab1 varlist [if] [in] [weight] [, missing sort nolabel]   a one-way table of each variable
```

## `tsset`

```
  tsset timevar [, format(%fmt)]               declare time series
      e.g.  tsset year
```

## `xtset`

```
  xtset panelvar timevar                       declare panel (gap-aware L./F./D./S.)
      e.g.  xtset country year
```

## `xtdescribe`

```
  xtdescribe                                   summarize panel structure
      e.g.  xtdescribe   (requires xtset first; shows n, T, balance)
```

## `xtsum`

```
  xtsum [VARLIST] [if] [in]                    overall, between and within summary of panel data
```

## `xtreg`

```
  xtreg y x1 x2 ... [if] [in], fe|re|be [vce(robust|cluster v)]   panel regression
      e.g.  xtreg growth L.growth pop, fe
            (requires xtset; fe: within, re: random effects, be: between;
             with none of the three it is re, as in Stata)
```

## `hausman`

```
  hausman                                       FE vs RE specification test
      e.g.  xtreg y x, fe
            xtreg y x, re
            hausman   (Ho: cov(u_i, x) = 0; rejection means use FE)
```

## `logit`

```
  logit y x1 x2 ... [if] [in] [, vce(robust|cluster v)]   logistic regression (no weights yet)
      e.g.  logit voted income education, vce(cluster county)
```

## `probit`

```
  probit y x1 x2 ... [if] [in] [, vce(robust|cluster v)]   probit regression (no weights yet)
      e.g.  probit voted income education, vce(robust)
```

## `ivregress`

```
  ivregress 2sls y [exog] (endog = instruments) [exog] [if] [in] [, vce(robust|cluster v) small]
      Two-stage least squares with first-stage F diagnostic.
      e.g.  ivregress 2sls wage educ (exper = age momeduc daddyEduc)
```

## `poisson`

```
  poisson y x1 x2 ... [if] [in] [, vce(robust|cluster v)]   poisson regression (no weights yet)
      e.g.  poisson accidents speed_limit population, vce(cluster state)
```

## `arima`

```
  arima y [exog], arima(p d q) | ar(numlist) ma(numlist) [sarima(P D Q s) noconstant vce(opg|oim)]
      ar(1/2) is arima(2 0 0); a list may have a gap: ar(1 4) has the lags 1 and 4
      exact-ML ARIMA/ARMAX; sarima() = multiplicative seasonal terms
      then: predict v [, xb | y | residuals | yresiduals]; after tsappend the rows beyond the data hold forecasts
      e.g.  arima gdp, arima(1 1 1)   arima lp, arima(0 1 1) sarima(0 1 1 12)
            arima cpi unemp, arima(2 0 1)        ARMAX(2,1) with exog regressor
```

## `margins`

```
  margins , dydx(*|varlist) [atmeans]            average marginal effects
      e.g.  logit y x1 x2
            margins, dydx(*)              AME for all regressors
            margins, dydx(x1) atmeans     MEM for x1 at sample means
```

## `estimates`

```
  estimates store|restore|dir|drop|table          named estimates ledger
      e.g.  regress y x1 x2
            estimates store m1
            regress y x1 x2 x3
            estimates store m2
            estimates table m1 m2, se star  stats(N r2 rmse)
```

## `est`

```
  est = estimates  (short form)                   see `help estimates`
```

## `estout`

```
  estout [names] [, format(latex|markdown|plain) se|t|p stars stats(...)]
      Side-by-side LaTeX/markdown/plain table of stored estimates.
      e.g.  estout m1 m2, stats(N r2 rmse) using table.tex
```

## `collapse`

```
  collapse (stat) v1 [new = v2] ... [if] [in] [weight] [, by(g)]   aggregate to groups
      e.g.  collapse (mean) gdp pop, by(region year)
```

## `eststo`

```
  eststo [NAME]   keep the current e() results under a name;   eststo clear;   eststo [NAME]: command
```

## `estpost`

```
  estpost tabstat varlist [if] [in], statistics(mean sd count ...) [listwise]   post the statistics as e(mean), e(sd), ...
```

## `estadd`

```
  estadd matrix NAME = M [, replace]   add a matrix to the current e() results
```

## `esttab`

```
  esttab [NAMES] [using FILE], cells("mean(fmt(2)) sd(fmt(2))") [label nonumbers mtitles() collabels() refcat() title() note() noobs replace tab csv rtf]
      a table of the statistics kept by eststo (tab-separated, comma-separated, fixed or RTF)
```

## `matrix`

```
  matrix NAME = e(b)|e(V)|r(name)|e(name)|OTHER|(1,2\3,4);  matrix list NAME;  matrix dir;  matrix drop NAME|_all
      a copy of a stored matrix; NAME[i,j], rowsof(NAME), colsof(NAME) in an expression (no matrix expressions)
```

## `append`

```
  append using FILE [FILE ...] [, generate(newvar) keep(varlist) force]   add the rows of other files below
```

## `levelsof`

```
  levelsof var [if] [in] [, local(name) clean separate(text) missing]   the distinct values, in r(levels)
```

## `ds`

```
  ds [varlist] [, has(type numeric|string) not(type ...)]   variable names, in r(varlist)
```

## `expand`

```
  expand [=]exp [if] [in] [, generate(newvar)]   each row becomes exp copies of itself
```

## `fillin`

```
  fillin varlist                                a row for every combination of the values; _fillin marks the rows added
```

## `tsappend`

```
  tsappend, add(#)                              # periods after the last one (for each panel), every variable but time missing
      e.g.  tsappend, add(8)   then   predict f, xb   after arima: the rows added hold the forecasts
```

## `tsfill`

```
  tsfill [, full]                               a row for every time the data skip (after tsset or xtset)
```

## `xtile`

```
  xtile newvar = exp [if] [in] [weight] [, nquantiles(#) cutpoints(var)]   quantile groups
```

## `pctile`

```
  pctile newvar = exp [if] [in] [weight] [, nquantiles(#) genp(newvar)]   the quantiles themselves, in the first rows of newvar
      e.g.  pctile dec = income, nquantiles(10) genp(pct)
```

## `_pctile`

```
  _pctile exp [if] [in] [weight] [, nquantiles(#) | percentiles(numlist)]   quantiles in r(r1), r(r2), ...
      e.g.  _pctile income, percentiles(10 50 90)   then   display r(r2)
```

## `joinby`

```
  joinby [varlist] using FILE [, unmatched(none|both|master|using) _merge(newvar)]
      every row of the data with every row of the file that has the same values of varlist (all pairs within a group);
      unmatched() keeps the rows only one side has, and _merge then tells 1 master, 2 using, 3 both
```

## `cross`

```
  cross using FILE
      every row of the data with every row of the file (N1 x N2 rows); a variable both have keeps the values in memory
```

## `stack`

```
  stack varlist [if] [in], {into(newvars) | group(#)} [clear wide]
      the variables of varlist in groups, one group under the other; _stack numbers the groups;
      wide keeps the variables of varlist that are not among the new ones
```

## `xpose`

```
  xpose, clear [varname format format(%fmt) promote]
      observations become variables (v1, v2, ...) and variables observations; varname adds _varname, the old names
```

## `split`

```
  split strvar [if] [in] [, generate(stub) parse(strings) limit(#) notrim destring ignore("chars") force]
      the parts of a string as new variables stub1, stub2, ...; r(nvars), r(varlist)
```

## `tempvar`

```
  tempvar name [name ...]                       local macros holding unused variable names; dropped when the do-file ends
```

## `input`

```
  input [type] var [[type] var ...] / rows / end   type in rows of data
```

## `merge`

```
  merge 1:1|m:1|1:m keyvars using FILE [, ...] join master with using file
      e.g.  merge 1:1 country year using gdp.tea   (m:m is rejected by design)
```

## `reshape`

```
Sort, reshape & combine
  sort varlist                                 ascending stable sort
  gsort [+-]var [+-]var ...                    sort with per-key direction
  reshape long|wide stubs , i(idvars) j(jvar)  pivot wide<->long (in-place)
  merge 1:1|m:1|1:m keyvars using FILE [, ...] join master with using file
  joinby [varlist] using FILE [, unmatched(none|both|master|using) _merge(newvar)]
  cross using FILE
  append using FILE [FILE ...] [, generate(newvar) keep(varlist) force]   add the rows of other files below
  stack varlist [if] [in], {into(newvars) | group(#)} [clear wide]
  xpose, clear [varname format format(%fmt) promote]
  expand [=]exp [if] [in] [, generate(newvar)]   each row becomes exp copies of itself
  fillin varlist                                a row for every combination of the values; _fillin marks the rows added
  tsfill [, full]                               a row for every time the data skip (after tsset or xtset)
  tsappend, add(#)                              # periods after the last one (for each panel), every variable but time missing
  collapse (stat) v1 [new = v2] ... [if] [in] [weight] [, by(g)]   aggregate to groups
'help CMD' shows a command's full syntax line(s).
```

## `recode`

```
  recode varlist (rules) [if] [in] [, gen(stub) copyrest]   map values
      e.g.  recode score (1/3=1)(4/6=2)(7/10=3) (missing=.), gen(score_g)
```

## `encode`

```
  encode strvar, generate(newvar) [label(name)]  map strings to integers + value label
```

## `decode`

```
  decode intvar, generate(newvar)              inverse of encode (codes back to strings)
```

## `destring`

```
  destring varlist, {replace|generate(stub)} [force] [ignore("chars")]   str -> num
      e.g.  destring z4, replace force   (junk values become missing)
```

## `tostring`

```
  tostring varlist, {replace|generate(stub)} [force] [format(%fmt)]      num -> str
```

## `codebook`

```
  codebook [varlist]                           type, uniques, missing, range
```

## `import`

```
  import excel FILE [, sheet(name) cellrange(A17[:AF22000]) firstrow case(preserve|lower|upper) clear]
      cellrange restricts to a sheet rectangle; with firstrow its first row is the header row
import delimited FILE [, delimiters(...) rowrange(r1[:r2]) colrange(c1[:c2]) case(lower|preserve|upper) clear]
      e.g.  import excel "WPP2024.xlsx", sheet("Estimates") cellrange(A17:AF22000) firstrow case(lower) clear
```

## `export`

```
  export delimited [vars] using FILE [if] [in] [, replace nolabel delimiter(tab)]   write CSV/TSV
export excel     [vars] using FILE [if] [in] [, replace nolabel firstrow(variables) sheet("S")]   write .xlsx
      e.g.  export delimited country year gdp using out.csv if year>=2000, replace
```

## `save`

```
  save FILE [, replace]                        write Stata .dta (default) or .tea
      e.g.  save mydata.dta, replace        — emits Stata-compatible .dta
      e.g.  save mydata.tea, replace        — native tea binary
```

## `outreg2`

```
  outreg2 using FILE [, replace|append ctitle() dec() bdec() adec() se label
      symbol() alpha() keep() drop() nocons noaster nor2 noobs nonotes
      addstat("Name", expr, ...) addtext() addnote()]
      regression-table exporter: FILE is a tab-separated table;
      with excel: NAME.txt and an XML spreadsheet (FILE if it ends in .xls or .xml,
      else NAME.xml), as outreg2 writes them.  An option not in this list is an error
```

## `which`

```
  which CMD  — report whether CMD is a built-in tea command
```

## `type`

```
  type FILE                                    print a text file
```

## `ssc`

```
  ssc install PKG [, replace]  — accepted and skipped (no package system)
```

## `net`

```
  net install PKG [, from() replace]  — accepted and skipped (no package system)
```

## `isid`

```
  isid varlist  — error 459 unless varlist uniquely identifies obs
```

## `duplicates`

```
  duplicates report [varlist] | duplicates drop [varlist, force] |
      duplicates tag [varlist], generate(NEW)     NEW = number of other rows with the same values
```

## `tempfile`

```
  tempfile NAME...  — set local macros to fresh temp-file paths
```

## `tempname`

```
  tempname NAME...  — set local macros to fresh scratch names
```

## `constraint`

```
  constraint [define] # expr = expr | list | drop #|_all      linear constraints
      a term: a parameter ([eq]name), a number, or a parameter times a number, a scalar or (an expression of them),
      read when the model is fitted:  constraint 7 [y]e.y = [s1]e.s1*40*k*(1-rho)
```

## `dfactor`

```
  dfactor (y1 y2 ... [= exog][, noconstant ar(1)]) (f1 [f2..] = , ar(#))
      dynamic factors; obs-eq ar(1) = idiosyncratic AR errors; smfactor(stub)
```

## `areg`

```
  areg y x.. [if] [in], absorb(v) [robust cluster(v) vce(..)]   absorbed fixed effects
```

## `xtabond`

```
  xtabond y [x..], lags(1) noconstant [twostep robust|vce(robust) maxldep(#)] Arellano-Bond GMM; twostep robust: Windmeijer-corrected standard errors
```

## `xtivreg`

```
  xtivreg y [x..] (endo = inst..) [if] [in] [, re ec2sls nosa | fe] [vce(robust) small]   panel IV: random effects (G2SLS, the default; EC2SLS) or fixed effects
```

## `table`

```
  table rowvar [colvar] [if] [in] [, statistic(stat [varlist]).. nformat(%fmt [stat..]) nototals missing]
      frequencies, or the statistics asked for, by the levels of one or two variables (Stata 17's table)
      stats: frequency percent mean sd variance semean cv median min max range total count p1-p99 q1 q2 q3 iqr
      table (rowvar) (colvar) and table () (colvar) too; one variable to a dimension
```

## `estat`

```
  estat ic                                     AIC and BIC of the last estimates (needs e(ll) and e(rank))
  after regress:  estat vif [, uncentered]   estat hettest [varlist] [, rhs iid fstat]   estat ovtest [, rhs]
                  estat imtest [, white]   estat durbinalt [, lags(numlist) small]
  after ivregress 2sls:  estat firststage   estat endogenous   estat overid
                  estat dwatson   estat bgodfrey [, lags(numlist) nomiss0]   estat archlm [, lags(numlist)]
  after any fit:  estat summarize   estat vce [, correlation]
```

## `sspace`

```
  sspace (s L.s.., state [noerror noconstant]).. (y s.. [, noerror noconstant])..
      constraints may name the variances: [/state]var(s) = 0.25, [/state]var(s) = 0.1*[/observable]var(y)
      , constraints(#) covstate(identity|diagonal) [diffuse smstates(stub)]
      linear state-space models; diffuse = nonstationary initialization
      the error form:  sspace (s L.s.. x.. e.s, state [noconstant]).. (y s.. x.. L.y e.y [, noconstant]).. [if] [in], constraints(#)
            e.NAME is the error of an equation, with a coefficient (a standard deviation) that constraints can tie;
            regressors and lags of the dependent variable in the observation equations
            states start stationary where the transition's roots are inside the unit circle, diffuse where they are on it
      then: predict v, states [smethod(onestep|filter|smooth) equation(state) rmse(se)]   and   estat ic
```

## `ucm`

```
  ucm Y, model(llevel|lltrend|rwalk|rwdrift|ntrend) [seasonal(#) cycle smstate(NEW)]
      unobserved components; cycle = damped stochastic cycle (damping+frequency)
```

## `var`

```
  var Y1 Y2 ...[, lags(1/p)]                  reduced-form VAR
```

## `vargranger`

```
  vargranger                                   Granger Wald tests after var
```

## `irf`

```
  irf create NAME, set(FILE[, replace]) [step(#) replace]   impulse responses after var, to an irf file
  irf set FILE[, replace];  irf create[, step(#)] | irf table [irf|oirf]   (in memory, for irf table)
```

## `lpirf`

```
  lpirf VAR[, step(#) lags(1/#) newey]        local-projection IRFs of one variable; e(b), e(V)
```

## `vecrank`

```
  vecrank Y1 Y2 ...[, lags(#)]                Johansen trace test; e(trace), e(max), e(lambda), e(ll), e(k_ce95)
```

## `newey`

```
  newey Y XS, lag(#)                           OLS with Newey-West (HAC) SEs
```

## `dfuller`

```
  dfuller VAR[, lags(#) trend drift noconstant regress]  augmented Dickey-Fuller
```

## `pperron`

```
  pperron VAR[, lags(#) trend noconstant regress]        Phillips-Perron unit-root test
```

## `tsfilter`

```
  tsfilter hp|bk|hamilton NEW = VAR[, opts]    business-cycle filters
```

## `ttest`

```
  ttest VAR == # | VAR1 == VAR2 | VAR, by(G)  [if] [in]   t tests (one-sample, paired, two-sample)
```

## `correlate`

```
  correlate [varlist] [if] [in][, means covariance]  correlation (listwise)
```

## `corr`

```
  corr ...                                     abbreviation of correlate
```

## `pwcorr`

```
  pwcorr varlist [if] [in] [, sig obs star(#) print(#)]  — pairwise correlation matrix
```

## `file`

```
  file open H using F, write [replace|append] | file write H "..." _n | file close H
```

## `confirm`

```
  confirm [new] file FILENAME | confirm [new|numeric|string] variable NAME
      error (601/602/111/110/7) unless the condition holds; use with
      capture:  capture confirm file f.dta
                if _rc { <create it> }
```

## `history`

```
  history [N] | history save FILE [, replace] | history clear
      list, export, or clear this session's interactive commands
      (native REPL arrow-key history persists in ~/.tea_history;
       the browser edition persists history in the browser)
```

## `sysuse`

```
  sysuse dir | sysuse NAME [, clear]
      load a practice dataset bundled inside the tea binary
      e.g.  sysuse grunfeld, clear
            xtset firm year
            xtreg invest value capital, fe
```

## `use`

```
  use FILE [, clear]                           read Stata .dta, .tea, .csv, or .tsv
      e.g.  use mydata.dta, clear            — extension dispatch decides format
      'use foo' with no extension looks for foo.dta (Stata default).
```

## `clear`

```
  clear                                        drop all data in current frame
```

## `error`

```
  error #                                      abort with return code # (Stata do-file assertions)
```

## `compress`

```
  compress                                     accepted for compatibility; tea storage is already minimal
```

## `status`

```
  status                                       one-line summary: source, obs, vars, memory, sort/xtset state
```

## `frame`

```
  frame create|change|copy|rename|put|drop|dir  multiple datasets
      e.g.  frame create alt   |   frame change alt   |   frame put x y, into(alt)
```

## `regress`

```
  regress y x1 x2 ... [if] [in] [weight] [, noconstant robust cluster(var)]   OLS
      e.g.  regress gdp_growth investment trade if year>=2000, cluster(country)
```

## `predict`

```
  predict [type] newvar [if] [in] [, xb residuals]                        predict from last fit
      after arima: xb y residuals yresiduals
      after sspace in the error form: xb|states|residuals|rstandard [smethod(onestep|filter|smooth) equation() rmse()]
```

## `test`

```
  test v1 v2 ...                                                           Wald F-test (joint zero)
```

## `testparm`

```
  testparm varlist                                                         Wald test that the listed coefficients (i.x: all levels) are zero
```

## `lincom`

```
  lincom <linear combo of coefs>                                          point estimate + SE of L'b
```

## `help`

```
  help [cmd]                                   list commands or show one's syntax
```

## `pwd`

```
  pwd                                          print working directory
```

## `cd`

```
  cd DIR                                       change working directory
```

## `mkdir`

```
  mkdir DIR [, recursive]                      create directory (recursive = mkdir -p)
```

## `dir`

```
  dir [pattern]                                list files in current directory
```

## `rmdir`

```
  rmdir DIR                                    remove empty directory
```

## `erase`

```
  erase FILE  |  rm FILE                       delete a file
```

## `copy`

```
  copy SRC DST [, replace]                     copy a file
```

## `do`

```
  do FILENAME [arguments]                      run another do-file; it has locals of its own, and its arguments are `1' `2' ...
```

## `args`

```
  args NAME1 [NAME2 ...]                       the do-file's arguments under names: local NAME1 is `1', NAME2 is `2' ...
```

## `preserve`

```
  preserve                                     snapshot the data in memory
```

## `restore`

```
  restore [, not preserve]                     bring the preserve snapshot back
```

## `version`

```
  version                                      tea version & build info
```

## `log`

```
  log using FILE [, replace append] | log close   tee output to a file
```

## `exit`

```
  exit [#] [, clear STATA]                      leave tea; in a do-file, end that do-file (STATA: leave tea)
```

## Native statements

Handled by the interpreter before command dispatch:
`display`, `assert`, `shell` (and the `!cmd` escape), `#delimit`,
`local`, `global`, `foreach`, `forvalues`, `while`, `if`/`else`,
`capture`, `quietly`, `program define`, and comments (`*`, `//`, `///`).
