* 112_project_run
* v1.6.105: what a research project of Mico's needed to run (a
* multivariate filter of GDP; data preparation, models, charts), and the
* commands built in the same release.
*
* 1. generate and replace say what Stata says: generate nothing, or the
*    number of missing values made; replace the number of real changes.
clear
set obs 6
generate x = _n
generate y = x if x > 2
replace x = 10 if x == 1
replace x = 10 if x == 10
replace y = . if x == 3
replace y = 0 if y == .
* 2. list and tabulate write a number that is no integer with %9.0g, in
*    full (1970.75 was 1971)
generate q = 1970 + _n/4
list q in 1/3
* 3. #delimit ; within a block
forvalues i = 1/2 {
    #delimit ;
    display "block "
        `i' ;
    #delimit cr
    display "after " `i'
}
* 4. tsappend, and the sample of a ts command ending in empty rows
clear
set obs 40
generate t = _n
tsset t
generate double z = sin(t/3) + t/20
tsappend, add(4)
count
count if z < .
capture noisily tsappend, add(2) last(50)
display _rc
* 5. arima with ar(1/2), and predict after it: xb is the one-step
*    forecast, also in the appended rows; y is in levels; residuals
* (the tables are not shown: the number of iterations to this maximum
* differs between the native and the browser build)
quietly arima z, ar(1/2)
display %9.2f e(ll) " " e(N)
predict f, xb
predict r, r
count if f < .
count if r < .
display %9.6f r[10] - (z[10] - f[10])
* (a list of lags with a gap was refused until v1.6.107: test 117)
capture noisily arima z, ar(0 3)
display _rc
quietly arima z, arima(1,1,0)
display %9.2f e(ll) " " e(N)
predict fy, y
predict fd, xb
display %9.6f fy[20] - (z[19] + fd[20])
capture noisily predict bad, mse
display _rc
capture noisily predict bad2, dynamic(30)
display _rc
* a hole in the sample is refused, not squeezed out
replace z = . in 20
capture noisily arima z, ar(1)
display _rc
* 6. predict, r after regress: any prefix of residuals
sysuse grunfeld, clear
quietly regress invest value capital
predict e1, r
predict e2, resid
display %9.6f e1[1] - e2[1]
* 7. do FILE with arguments, args, and the do-file's own locals
local mine "kept"
do tests/fixtures/args_sub.do alpha "two words" `"three more words"' fourth
display "[`mine'] [`leak'] [`first']"
do tests/fixtures/args_sub
* 8. describe, short
describe, short
* 9. joinby: every pair of rows that agree on the key
clear
input id str1 a x
1 "p" 10
1 "q" 11
2 "r" 20
4 "s" 40
end
save /tmp/tea_t112_m.dta, replace
clear
input id y str2 b
1 100 "aa"
1 101 "bb"
1 102 "cc"
2 200 "dd"
3 300 "ee"
end
save /tmp/tea_t112_u.dta, replace
use /tmp/tea_t112_m.dta, clear
joinby id using /tmp/tea_t112_u.dta
list
use /tmp/tea_t112_m.dta, clear
joinby id using /tmp/tea_t112_u.dta, unmatched(both)
list
tabulate _merge
use /tmp/tea_t112_m.dta, clear
joinby using /tmp/tea_t112_u.dta, unmatched(master) _merge(mm)
list
capture noisily joinby id using /tmp/tea_t112_u.dta, update
display _rc
capture noisily joinby nosuch using /tmp/tea_t112_u.dta
display _rc
erase /tmp/tea_t112_m.dta
erase /tmp/tea_t112_u.dta
* 10. pctile and _pctile: the quantiles of summarize, detail
sysuse grunfeld, clear
pctile dec = invest, nquantiles(10) genp(pc)
list dec pc in 1/10
_pctile invest, percentiles(10 50 90)
display r(r1) " " r(r2) " " r(r3)
_pctile invest, nquantiles(4)
display r(r1) " " r(r2) " " r(r3)
quietly summarize invest, detail
display r(p10) " " r(p50) " " r(p90) " " r(p25) " " r(p75)
pctile med = invest [aweight=capital]
display med[1]
_pctile invest if firm == 1 [fweight=firm+1], p(25(25)75)
display r(r1) " " r(r2) " " r(r3)
capture noisily pctile dec = invest
display _rc
capture noisily _pctile invest, percentiles(0 50)
display _rc
* 11. export excel under an .xls name says which format it wrote
export excel firm year invest using /tmp/tea_t112.xls if year == 1935, firstrow(variables) replace
erase /tmp/tea_t112.xls
* 12. xtabond, twostep robust: Windmeijer's correction.  The numbers of
*     the last line are those of an independent computation (numpy, the
*     derivative of the second step by finite differences).
clear
set obs 800
generate id = ceil(_n/8)
generate t = _n - 8*(id - 1)
quietly xtset id t
generate double a = mod(id*id*7919 + id*104729, 1009)/1009 - .5
generate double x = mod(_n*_n*7907 + _n*104723, 997)/997 - .5
generate double e = mod(_n*_n*7901 + _n*104717, 991)/991 - .5
generate double y = a + x + e
forvalues s = 2/8 {
    quietly replace y = .5*L.y + x + a + e if t == `s'
}
xtabond y x, lags(1) noconstant twostep
xtabond y x, lags(1) noconstant twostep robust
display %10.7f _se[L.y] " " %10.7f _se[x]
quietly xtabond y x, lags(1) noconstant twostep vce(robust)
display %10.7f _se[L.y] " " %10.7f _se[x]
display " 0.0828319  0.0609174"
capture noisily xtabond y x, lags(1) noconstant twostep vce(cluster id)
display _rc
