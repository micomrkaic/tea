* 101_stored_results
* What the comparison block q needed before it could be written (v1.6.87):
*  (1) _b[] / _se[] of a name the model does not have is an error (111;
*      301 when nothing has been estimated).  It was a missing value.
*  (2) xtabond: coefficients under the names the table shows, L.y and
*      the regressors' own names (Ly and Dx until v1.6.86, and nothing
*      else worked); e(N), e(N_g); noconstant accepted
*  (3) xtivreg: e(N), e(N_g)
*  (4) ucm, sspace: e(N)
*  (5) tsfilter bk: smaorder(), Stata's name for k()
display "=== 1. a coefficient that is not there ==="
capture display _b[x]
display "before any estimation: rc = " _rc
sysuse grunfeld, clear
quietly regress invest value
capture display _b[capital]
display "_b: rc = " _rc
capture display _se[capital]
display "_se: rc = " _rc
capture scalar s = 2*_b[capital]
display "in an expression: rc = " _rc
capture noisily display _b[capitl]
display "the ones that are there: " %9.5f _b[value] " " %9.5f _b[_cons]

display "=== 2. xtabond ==="
* a panel of 100 by 8 made from residues of squares, the one block q of
* the comparison uses (Grunfeld's ten firms give 173 instruments, and
* the last digits then depend on the linear algebra library)
preserve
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
xtabond y x, lags(1) noconstant
display "b: " %9.5f _b[L.y] " " %9.5f _b[x]
display "se: " %9.5f _se[L.y] " " %9.5f _se[x]
display "N = " e(N) ", N_g = " e(N_g) ", sargan = " %9.3f e(sargan)
capture display _b[D.x]
display "the old name D.x: rc = " _rc
capture display _b[Ly]
display "the old name Ly: rc = " _rc
restore

display "=== 3. xtivreg ==="
quietly xtset firm year
generate double lv = L.value
quietly xtivreg invest capital (value = lv), fe
display "b: " %9.5f _b[value] " " %9.5f _b[capital]
display "N = " e(N) ", N_g = " e(N_g)

display "=== 4. ucm, sspace ==="
sysuse nile, clear
quietly tsset year
quietly ucm flow, model(llevel)
display "ucm: N = " e(N) ", ll = " %10.4f e(ll)
sysuse airline, clear
generate t = _n
quietly tsset t
generate lp = ln(passengers)
generate dlp = D.lp
constraint drop _all
constraint 1 [dlp]u = 1
quietly sspace (u L.u, state noconstant) (dlp u, noerror), constraints(1) covstate(diagonal)
display "sspace: N = " e(N) ", ll = " %10.4f e(ll)
quietly arima dlp, arima(1,0,0)
display "arima, the same model: ll = " %10.4f e(ll)
constraint drop _all

display "=== 5. tsfilter bk, smaorder() ==="
quietly tsfilter bk c1 = lp, minperiod(6) maxperiod(32) smaorder(12)
quietly tsfilter bk c2 = lp, minperiod(6) maxperiod(32) k(12)
quietly count if c1 != c2
display "smaorder(12) and k(12) differ in " r(N) " rows"
quietly count if !missing(c1)
display "rows filtered: " r(N)
