* 89_stata_run1 — what the first comparison with Stata changed (v1.6.66).
* The numbers themselves are checked by `make compare-test` against
* tools/compare/stata19.pins; this file pins the behaviours around them.
sysuse grunfeld, clear
* missing() looks at every argument
gen a = invest
replace a = . in 1/3
gen b = value
replace b = .a in 3/7
count if missing(a, b)
* ttest, by(): group 1 is the smaller value, wherever it sits in the data
gen byte late = year >= 1945
gsort -year
quietly ttest invest, by(late)
display "N_1 = " r(N_1) " (late == 0)   N_2 = " r(N_2) "   t = " %8.4f r(t)
quietly ttest invest, by(late) unequal
local dfs = r(df_t)
quietly ttest invest, by(late) welch
display "Satterthwaite df = " %8.4f `dfs' "   Welch df = " %8.4f r(df_t)
sort firm year
* xtreg, fe reports the average intercept as _cons
quietly xtset firm year
quietly xtreg invest value capital, fe
display "fe: _cons = " %10.5f _b[_cons] "  se = " %9.5f _se[_cons]
estimates store fe
* a robust fe fit afterwards must not take the stored model's place
quietly xtreg invest value capital, fe vce(robust)
display "fe robust: se(value) = " %10.8f _se[value]
quietly xtreg invest value capital, re
display "re: b(value) = " %10.8f _b[value] "  sigma_u = " %9.5f e(sigma_u)
estimates store re
quietly hausman fe re
display "hausman fe re: chi2 = " %8.5f r(chi2) "  p = " %6.4f r(p)
capture noisily hausman fe nosuch
display "hausman with an unknown name: rc=" _rc
* ivregress: no finite-sample factors unless small is given
gen t = year - 1934
quietly ivregress 2sls invest t (value = capital)
local se0 = _se[value]
quietly ivregress 2sls invest t (value = capital), small
display "small / default se = " %10.8f _se[value]/`se0' "   sqrt(N/(N-K)) = " %10.8f sqrt(200/197)
* probit: observed information, converged coefficients
gen byte hi = invest > 100
quietly probit hi value capital
display "probit: b(value) = " %12.9f _b[value] "  se = " %12.9f _se[value]
quietly logit hi value capital, vce(robust)
display "logit robust: se(value) = " %12.9f _se[value]
* unit-root p-values and arima
sysuse airline, clear
gen t = _n
quietly tsset t
gen lp = ln(passengers)
quietly dfuller lp, lags(2)
display "dfuller: Zt = " %8.5f r(Zt) "  p = " %8.6f r(p)
quietly arima lp, arima(0,1,1)
display "arima(0,1,1): theta = " %10.7f _b[ARMA:L.ma] " = " %10.7f _b[ma1] "  sigma = " %9.7f e(sigma) "  cons = " %10.8f _b[lp:_cons]
* --- second run (v1.6.67) ---
* xtreg: a cluster variable that cuts across panels is refused
sysuse grunfeld, clear
quietly xtset firm year
capture noisily xtreg invest value capital, fe vce(cluster year)
display "xtreg, fe vce(cluster year): rc=" _rc
quietly xtreg invest value capital, fe vce(cluster firm)
display "xtreg, fe vce(cluster firm): se(value) = " %10.8f _se[value]
quietly xtreg invest value capital, fe
display "fe: sigma_u = " %9.5f e(sigma_u) "  rho = " %8.6f e(rho) "  r2_b = " %8.6f e(r2_b)
* arima: outer-product-of-gradients standard errors unless vce(oim)
sysuse airline, clear
gen t = _n
quietly tsset t
gen lp = ln(passengers)
quietly arima lp, arima(0,1,1)
local opg = _se[ma1]
quietly arima lp, arima(0,1,1) vce(oim)
display "arima se(ma1): opg = " %8.6f `opg' "   oim = " %8.6f _se[ma1]
capture noisily arima lp, arima(0,1,1) vce(robust)
display "arima vce(robust): rc=" _rc
* unit-root tests without a constant report no p-value
quietly dfuller lp, noconstant
display "dfuller, noconstant: Zt = " %7.4f r(Zt) "  r(p) = " r(p)
