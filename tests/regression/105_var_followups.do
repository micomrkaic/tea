* 105_var_followups
* v1.6.93:
*  (1) a command that leaves e() results and no estimate (var, vecrank)
*      retires the estimate of an earlier command: predict, test,
*      estimates store and e(b) no longer use the old regression
*  (2) var leaves e(b), e(V), e(Sigma); vecrank its vectors; lpirf e(b), e(V)
*  (3) irf create NAME, set(FILE) writes an irf file (a Stata dataset)
*  (4) vargranger and irf create ask that the var be the last estimation
* v1.6.94: lpirf as Stata estimates it (run 21): y[t+h-1] on the lags,
*      every step on the same rows, variance / T, covariance between steps
display "=== 1. an old estimate is not the current one ==="
sysuse grunfeld, clear
quietly regress invest value capital
matrix b0 = e(b)
display colsof(b0)
keep if firm <= 2
keep firm year invest
quietly reshape wide invest, i(year) j(firm)
quietly tsset year
quietly var invest1 invest2, lags(1/2)
capture noisily predict double yh
display "rc = " _rc
capture noisily test invest1
display "rc = " _rc
capture noisily estimates store m1
display "rc = " _rc

display "=== 2. var: e(b), e(V), e(Sigma) ==="
matrix b = e(b)
matrix V = e(V)
matrix S = e(Sigma)
display rowsof(b) " " colsof(b) " " rowsof(V) " " colsof(V) " " rowsof(S) " " colsof(S)
display (b[1,1] == _b[invest1:L.invest1]) " " (b[1,2] == _b[invest1:L2.invest1]) " " (b[1,3] == _b[invest1:L.invest2]) " " (b[1,5] == _b[invest1:_cons]) " " (b[1,6] == _b[invest2:L.invest1]) " " (b[1,10] == _b[invest2:_cons])
display (abs(sqrt(V[2,2]) - _se[invest1:L2.invest1]) < 1e-9) " " (abs(sqrt(V[9,9]) - _se[invest2:L2.invest2]) < 1e-9) " " (V[1,6] == V[6,1])
display %9.5f b[1,1] " " %9.5f b[1,7] " " %9.6f V[1,6] " " %9.2f S[1,1] " " %9.2f S[2,1] " " %9.2f S[2,2]

display "=== 3. vecrank ==="
quietly vecrank invest1 invest2, lags(2)
display e(N) " " e(k_eq) " " e(n_lags) " " e(k_ce95) " " e(k_cesbic) " " e(k_cehqic) " [" e(cmd) "] [" e(trend) "]"
matrix t = e(trace)
matrix mx = e(max)
matrix la = e(lambda)
matrix ll = e(ll)
matrix kr = e(k_rank)
matrix ic = e(sbic)
display colsof(t) " " colsof(mx) " " colsof(la) " " colsof(ll) " " colsof(kr) " " colsof(ic)
display %8.4f t[1,1] " " %8.4f t[1,2] " " %8.4f mx[1,1] " " %7.5f la[1,1] " " %7.5f la[1,2]
display %9.4f ll[1,1] " " %9.4f ll[1,2] " " %9.4f ll[1,3] " " kr[1,1] " " kr[1,2] " " kr[1,3] " " %7.4f ic[1,2]
* the trace statistic is the sum of the max statistics from there on
display abs(t[1,1] - mx[1,1] - mx[1,2]) < 1e-9
* vecrank's results are the current ones: the var is not
capture noisily vargranger
display "rc = " _rc
capture noisily irf create x1, set(/tmp/tea_reg105)
display "rc = " _rc
capture noisily matrix b = e(b)
display "rc = " _rc

display "=== 4. lpirf ==="
quietly lpirf invest1, lags(1/2) step(3)
matrix lb = e(b)
matrix lV = e(V)
matrix list lb
display colsof(lb) " " rowsof(lV) " " %8.5f lb[1,1] " " %8.5f lb[1,3] " " %8.5f sqrt(lV[2,2]) " " lV[1,2] " [" e(cmd) "] " e(step) " " e(lags)
lpirf invest1, lags(1/2) step(3)
* tea's own option: Newey-West errors, and no covariance between steps
quietly lpirf invest1, lags(1/2) step(3) newey
matrix nV = e(V)
display %8.5f sqrt(nV[1,1]) " " nV[1,2]
* lags(2) is lag 2 alone in Stata: not read as lags 1 to 2 any more
capture noisily lpirf invest1, lags(2) step(3)
display "rc = " _rc
quietly lpirf invest1, lags(1) step(2)
display e(lags) " " e(N)
capture noisily lpirf invest1 invest2
display "rc = " _rc
capture noisily lpirf invest1, lags(2/3)
display "rc = " _rc
capture noisily lpirf invest1, lags(1 3)
display "rc = " _rc

display "=== 5. the irf file ==="
quietly var invest1 invest2, lags(1/2)
irf create one, set(/tmp/tea_reg105, replace) step(3)
irf create two, step(2)
capture noisily irf create two
display "rc = " _rc
irf create two, step(1) replace
capture noisily irf create, set(/tmp/tea_reg105)
display "rc = " _rc
irf set
irf create, step(2)
irf table irf
use /tmp/tea_reg105.irf, clear
describe
tabulate irfname
list irfname step impulse response irf oirf if step == 1 & irfname == "one", noobs
quietly summarize fevd if irfname == "one" & step == 3 & response == "invest2"
display %8.6f r(sum) " " r(N)
quietly summarize cirf if irfname == "one" & step == 3 & impulse == "invest1" & response == "invest1"
display %8.5f r(mean)
capture erase /tmp/tea_reg105.irf
* with no file named and none active
sysuse grunfeld, clear
keep if firm == 1
quietly tsset year
quietly var invest value, lags(1)
irf set /tmp/tea_reg105b, replace
irf create a
capture erase /tmp/tea_reg105b.irf
