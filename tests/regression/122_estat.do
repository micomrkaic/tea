* v1.6.113: estat after regress -- vif, hettest, ovtest, dwatson,
* bgodfrey, archlm -- and estat summarize, estat vce.  The numbers were
* checked against the same statistics computed apart (numpy).
sysuse longley, clear
tsset year
regress employed gnp unemployed armedforces
display "=== vif ==="
estat vif
display %9.6f r(vif_1) " " %9.6f r(vif_3) " `r(name_1)' `r(name_3)'"
estat vif, uncentered
display "=== hettest ==="
estat hettest
display %10.7f r(chi2) " " r(df) " " %9.7f r(p)
estat hettest, rhs
estat hettest gnp, iid
display %10.7f r(chi2) " " r(df) " " %9.7f r(p)
estat hettest, fstat
display %10.7f r(F) " " r(df_m) " " r(df_r) " " %9.7f r(p)
display "=== ovtest ==="
estat ovtest
display %10.7f r(F) " " r(df) " " r(df_r) " " %9.7f r(p)
estat ovtest, rhs
display "=== dwatson, bgodfrey, archlm ==="
estat dwatson
display %10.8f r(dw) " " r(k) " " r(N)
estat bgodfrey, lags(1 2)
matrix a = r(chi2)
matrix p = r(p)
display %10.7f a[1,1] " " %10.7f a[1,2] " " %9.7f p[1,2] " " colsof(a)
estat bgodfrey, lags(2) nomiss0
estat archlm, lags(1/2)
matrix a = r(arch)
display %10.8f a[1,1] " " %10.8f a[1,2]
display "=== summarize, vce ==="
estat summarize
matrix s = r(stats)
display rowsof(s) " " colsof(s) " " %9.4f s[2,1] " " %9.4f s[2,2] " " s[2,3] " " s[2,4]
estat vce
estat vce, correlation
matrix v = r(V)
display %10.7f v[2,1]
display "=== after other estimates, and what is refused ==="
* a lag among the regressors, and the sample shorter than the data
sysuse nile, clear
tsset year
quietly regress flow L.flow L2.flow
estat dwatson
quietly estat bgodfrey, lags(1/3)
matrix a = r(chi2)
display %9.6f a[1,1] " " %9.6f a[1,3]
quietly estat hettest
display %9.6f r(chi2)
estat summarize
* the tests are for regress
quietly arima flow, ar(1)
capture noisily estat hettest
display _rc
estat vce
* not after weights; not when the data have changed
quietly regress flow L.flow [aweight = year]
capture noisily estat hettest
display _rc
quietly regress flow L.flow
replace flow = flow + 1 in 50
capture noisily estat ovtest
display _rc
quietly regress flow L.flow, noconstant
capture noisily estat vif
display _rc
capture noisily estat vif, uncentered
display _rc
quietly regress flow L.flow
capture noisily estat hettest nosuch
display _rc
capture noisily estat vif flow
display _rc
capture noisily estat imtest
display _rc
capture noisily estat bgodfrey, lags(0)
display _rc
* a panel is not a time series; the tests that need no order in time run
sysuse grunfeld, clear
xtset firm year
quietly regress invest value capital
capture noisily estat dwatson
display _rc
quietly estat hettest
display %9.5f r(chi2) " " r(df)
quietly estat vif
display %9.6f r(vif_1)
