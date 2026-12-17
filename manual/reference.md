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
