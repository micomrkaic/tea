* 90_factor_rules — factor variables the way Stata expands them (v1.6.68),
* which collinear variable is dropped, tests after asymptotic estimators,
* and the stored results of var, areg and unbalanced xtreg.
* The numbers are pinned in tools/compare; this file pins the behaviour.
sysuse grunfeld, clear
gen byte big = value > 1000
gen byte late = year >= 1945
gen byte era = 1 + (year >= 1942) + (year >= 1949)

* an interaction alone: every cell but the one where both are at base
quietly regress invest i.big#i.late
display "i.big#i.late: df_m = " e(df_m) "  b[0.big#1.late] = " %9.4f _b[0.big#1.late] "  b[1.big#0.late] = " %9.4f _b[1.big#0.late]
* with the main effects: only the cell where neither is at base
quietly regress invest i.big##i.late
display "i.big##i.late: df_m = " e(df_m) "  b[1.big#1.late] = " %9.4f _b[1.big#1.late]
* one main effect: the other factor's non-base levels within each level
quietly regress invest i.era i.era#i.big
display "i.era i.era#i.big: df_m = " e(df_m) "  b[1.era#1.big] = " %9.4f _b[1.era#1.big]
* a bare name inside # is a factor
quietly regress invest era#big
display "era#big: df_m = " e(df_m)
* a slope for every level, unless the variable is in the model too
quietly regress invest i.big#c.value
display "i.big#c.value: df_m = " e(df_m) "  b[0.big#c.value] = " %9.6f _b[0.big#c.value]
quietly regress invest i.big##c.value
display "i.big##c.value: df_m = " e(df_m) "  b[value] = " %9.6f _b[value] "  b[c.value] = " %9.6f _b[c.value]
quietly regress invest c.value##c.value
display "c.value##c.value: df_m = " e(df_m) "  b[c.value#c.value] = " %12.9f _b[c.value#c.value]

* base levels: ib#., ib(last), ib(freq), ibn.; a base level reads as 0
quietly regress invest value i.firm
display "base of i.firm: _b[1.firm] = " _b[1.firm] "  _b[1b.firm] = " _b[1b.firm] "  rank = " e(rank)
quietly regress invest value ib(last).firm
display "ib(last): _b[10.firm] = " _b[10.firm] "  _b[1.firm] = " %9.4f _b[1.firm]
quietly regress invest value ib3.firm
display "ib3: _b[3.firm] = " _b[3.firm] "  _b[1.firm] = " %9.4f _b[1.firm]
quietly regress invest ibn.era, noconstant
display "ibn., noconstant: df_m = " e(df_m) "  b[1.era] = " %9.4f _b[1.era]
capture noisily regress invest ib7.era
display "ib7.era with no level 7: rc = " _rc

* levels and base come from the estimation sample
quietly regress invest value i.firm if firm >= 3 & firm <= 5
display "firms 3 to 5: df_m = " e(df_m) "  _b[3.firm] = " _b[3.firm] "  _b[4.firm] = " %9.4f _b[4.firm]
quietly xtset firm year
quietly regress D.invest i.year if firm <= 2
display "D.invest on i.year: N = " e(N) "  df_m = " e(df_m) "  _b[1936.year] = " _b[1936.year] "  _b[1937.year] = " %9.4f _b[1937.year]

* joint tests with factor names
quietly regress invest value i.firm
quietly test 2.firm 3.firm
display "test 2.firm 3.firm: F(" r(df) ", " r(df_r) ") = " %9.4f r(F)
quietly testparm i.firm
display "testparm i.firm: F(" r(df) ", " r(df_r) ") = " %9.4f r(F)
capture noisily test 1.firm
display "test on a base level: rc = " _rc
capture noisily testparm i.late
display "testparm on a variable not in the model: rc = " _rc

* which collinear variable goes.  regress: variables go in largest
* first (most left on the diagonal of the cross products in deviations
* from the means), so of value, capital and their sum it is capital in
* every order, of three era indicators the early years, and the
* dependent variable has no say.  xtreg, areg, ivregress and the ML
* estimators: the later one in the list.
gen vc = value + capital
quietly regress invest value capital vc
display "value capital vc: rank = " e(rank) "  _b[capital] = " _b[capital] "  _b[vc] = " %9.6f _b[vc] "  _b[value] = " %9.6f _b[value]
quietly regress invest vc value capital
display "vc value capital: _b[capital] = " _b[capital] "  _b[vc] = " %9.6f _b[vc]
quietly regress invest capital value vc
display "capital value vc: _b[capital] = " _b[capital] "  _b[value] = " %9.6f _b[value]
gen byte e1 = year < 1942
gen byte e2 = year >= 1942 & year < 1949
gen byte e3 = year >= 1949
quietly regress invest e1 e2 e3
display "regress e1 e2 e3: omitted " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0)
quietly regress invest e3 e1 e2
display "regress e3 e1 e2: omitted " (_b[e3]==0) (_b[e1]==0) (_b[e2]==0)
gen ny = -invest
quietly regress ny value capital vc
display "regress -y value capital vc: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
quietly regress ny e3 e2 e1
display "regress -y e3 e2 e1: omitted " (_b[e3]==0) (_b[e2]==0) (_b[e1]==0)
quietly regress invest e1 e2 e3 value
display "regress e1 e2 e3 value: omitted " (_b[e1]==0) (_b[e2]==0) (_b[e3]==0) (_b[value]==0)
gen sy = invest - 1000
quietly regress sy value capital vc, noconstant
display "regress y-1000 value capital vc, noconstant: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
gen v2 = 2*value
quietly regress invest value capital vc v2
display "regress value capital vc v2: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0) (_b[v2]==0) "  rank = " e(rank)
gen vdup = value
quietly regress invest vdup value capital
display "regress vdup value capital: omitted " (_b[vdup]==0) (_b[value]==0) (_b[capital]==0)
quietly regress invest value capital vc [aweight = year]
display "regress [aweight]: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
* with weights the means and cross products are the weighted ones
* (run 7: capital here; tea 1.6.72, working on the design multiplied by
* sqrt(w), left out value)
quietly regress invest value capital vc [aweight = value]
display "regress [aweight = value]: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
quietly regress invest value capital vc [fweight = firm]
display "regress [fweight]: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0) "  N = " e(N)
quietly xtreg invest value capital vc, fe
display "xtreg fe value capital vc: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
quietly xtreg invest value capital vc, re
display "xtreg re value capital vc: omitted " (_b[value]==0) (_b[capital]==0) (_b[vc]==0)
quietly logit big e3 e2 e1
display "logit e3 e2 e1: omitted " (_b[e3]==0) (_b[e2]==0) (_b[e1]==0)
* ivregress leaves one out as well (it stopped with an error before
* v1.6.72): endogenous variables first, then the list
capture noisily ivregress 2sls invest capital vc (value = L.value)
display "ivregress with collinear regressors: rc = " _rc "  _b[vc] = " _b[vc] "  _se[vc] = " _se[vc] "  N = " e(N)
scalar bcap = _b[capital]
quietly predict double xbiv
quietly ivregress 2sls invest capital (value = L.value)
quietly predict double xbiv0
gen double dxb = abs(xbiv - xbiv0)
quietly summarize dxb
display "same fit as without vc: max difference of xb = " %9.2e r(max) "  coefficient " %9.2e abs(bcap - _b[capital])
quietly ivregress 2sls invest vc capital (value = L.value)
display "ivregress vc capital (value): omitted " (_b[vc]==0) (_b[capital]==0) (_b[value]==0)
quietly ivregress 2sls invest capital (value = L.value), small vce(cluster firm)
display "ivregress, small vce(cluster): e(df_r) = " e(df_r)
quietly ivregress 2sls invest capital (value = L.value), small
display "ivregress, small: e(df_r) = " e(df_r)
* a storage type before the name in predict
quietly regress invest value capital
predict double pd1
predict float pd2, residuals
capture confirm variable double
display "predict double made a variable called double: " (_rc == 0)
quietly summarize pd1
* five decimals: the mean is 145.95825 to within rounding, and four would
* print 145.9582 or 145.9583 by the last bit of the sum (native and WASM differ)
display "predict double: mean = " %10.5f r(mean)
quietly areg invest value capital vc, absorb(firm)
display "areg value capital vc: _b[capital] = " _b[capital] "  _b[vc] = " %9.6f _b[vc] "  df_m = " e(df_m)
gen byte d1 = firm <= 5
gen byte d2 = firm > 5
quietly regress invest d1 d2
display "d1 d2 _cons: _b[d2] = " _b[d2] "  _b[_cons] = " %9.4f _b[_cons]
quietly logit big d1 d2 capital
display "logit d1 d2: _b[d2] = " _b[d2] "  rank = " e(rank)

* tests after an asymptotic estimator are chi-squared
quietly xtreg invest value capital, re
quietly test value capital
display "after xtreg, re: chi2(" r(df) ") = " %9.3f r(chi2) "  r(F) = " r(F)
quietly lincom value + capital
display "lincom after re: z = " %9.4f r(z) "  r(t) = " r(t)
quietly xtreg invest value capital, fe
quietly test value capital
display "after xtreg, fe: F(" r(df) ", " r(df_r) ") = " %9.3f r(F)
display "fe: corr(u_i, Xb) = " %7.4f e(corr) "  F_f = " %8.3f e(F_f) "  g_avg = " e(g_avg) "  df_m = " e(df_m)
quietly xtreg invest value capital, re
display "balanced re: theta = " %6.4f e(theta) "  thta_50 = " e(thta_50)
quietly logit big i.era capital
quietly testparm i.era
display "after logit: chi2(" r(df) ") = " %9.4f r(chi2)

* margins: a derivative runs through every term the variable is in, and
* a factor level gets the change from its base level
quietly logit big i.era##c.capital invest
margins, dydx(*)
quietly margins, dydx(era) post
display "after post: _b[3.era] = " %9.6f _b[3.era] "  se = " %9.6f _se[3.era] "  e(cmd) = " e(cmd)
quietly regress invest c.value##c.value
quietly margins, dydx(value)
quietly poisson era value i.big
margins, dydx(*)
quietly logit big i.era capital
capture noisily margins, dydx(*) atmeans
display "atmeans with a factor variable: rc = " _rc
capture noisily margins, dydx(2.era#c.capital)
display "dydx of an interaction: rc = " _rc

* clustered standard errors: tests and intervals on clusters - 1 df
quietly regress invest value capital, vce(cluster firm)
display "regress, cluster: e(df_r) = " e(df_r) "  N_clust = " e(N_clust) "  rmse = " %8.4f e(rmse)
quietly test value
display "  test value: F(" r(df) ", " r(df_r) ")  p = " %9.7f r(p)
quietly xtreg invest value capital, fe vce(robust)
display "xtreg fe, robust: e(df_r) = " e(df_r) "  e(df_m) = " e(df_m) "  e(rank) = " e(rank) "  e(F) = " %8.4f e(F)
quietly test value capital
display "  test of both slopes: F = " %8.4f r(F)
quietly areg invest value capital, absorb(firm) vce(cluster firm)
display "areg, cluster: e(df_r) = " e(df_r)
quietly areg invest value capital, absorb(firm) vce(robust)
display "areg, robust: e(df_r) = " e(df_r)

* areg reports the constant, as xtreg fe does
quietly areg invest value capital, absorb(firm)
display "areg: _cons = " %9.4f _b[_cons] "  se = " %8.4f _se[_cons] "  r2 = " %6.4f e(r2) "  df_r = " e(df_r)

* unbalanced panel
drop if mod(_n, 7) == 0
drop if firm == 3 & year > 1944
quietly xtset firm year
quietly xtreg invest value capital, fe
display "unbalanced fe: N = " e(N) "  g_min = " e(g_min) "  g_max = " e(g_max) "  sigma_u = " %8.4f e(sigma_u)
quietly xtreg invest value capital, re
display "unbalanced re: theta min " %6.4f e(thta_min) "  median " %6.4f e(thta_50) "  max " %6.4f e(thta_max) "  chi2 = " %8.2f e(chi2)
quietly xtreg invest value capital, be
display "unbalanced be: rmse = " %8.4f e(rmse) "  F = " %7.3f e(F) "  df_r = " e(df_r)

* var: stored results, lag lists
sysuse grunfeld, clear
quietly keep if firm == 1
quietly tsset year
quietly var invest value capital, lags(1/2)
display "var: N = " e(N) "  ll = " %10.4f e(ll) "  aic = " %8.4f e(aic) "  sbic = " %8.4f e(sbic) "  neqs = " e(neqs)
display "var: b[invest:L.invest] = " %8.5f _b[invest:L.invest] "  se = " %8.5f _se[invest:L.invest] "  chi2_1 = " %8.3f e(chi2_1)
quietly var invest value, lags(1 3)
display "lags(1 3): N = " e(N) "  mlag = " e(mlag) "  b[invest:L3.invest] = " %8.5f _b[invest:L3.invest] "  b[invest:L2.invest]: not there"
capture display _b[invest:L2.invest]
display "asking for it: rc = " _rc
quietly var invest value, lags(1/2) dfk
display "dfk: se = " %8.5f _se[invest:L.invest]
quietly var invest value, lags(1/2)
display "ml:  se = " %8.5f _se[invest:L.invest]
capture noisily var invest value, lags(0)
display "lags(0): rc = " _rc
* margins has no mean function for arima
quietly arima invest, arima(1,0,0)
capture noisily margins, dydx(*)
display "margins after arima: rc = " _rc
