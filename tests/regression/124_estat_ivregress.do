* v1.6.115: estat after ivregress 2sls -- firststage, endogenous,
* overid -- and, after regress, the decomposition of estat imtest,
* estat durbinalt, and Stata's behavior found in run 38.  The numbers
* of the three tests after ivregress were checked against a separate
* computation by projection matrices (numpy).
sysuse longley, clear
tsset year
display "=== one instrumented variable ==="
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp)
display "`e(instd)' | `e(exogr)' | `e(insts)'"
estat firststage
matrix s = r(singleresults)
display %9.7f s[1,1] " " %9.7f s[1,2] " " %9.7f s[1,3] " " %9.6f s[1,4] " " s[1,5] " " s[1,6] " " %9.7f s[1,7] " " %9.6f r(mineig)
estat endogenous
display %9.7f r(durbin) " " %9.7f r(p_durbin) " " %9.7f r(wu) " " %9.7f r(p_wu) " " r(df) " " r(wudf_r)
estat overid
display %9.7f r(sargan) " " %9.7f r(p_sargan) " " %9.7f r(basmann) " " %9.7f r(p_basmann) " " r(df)
display "=== two instrumented variables ==="
quietly ivregress 2sls employed (gnp population = unemployed armedforces L.gnp)
estat firststage
display %9.6f r(mineig)
quietly estat endogenous
display %9.7f r(durbin) " " %9.7f r(wu) " " r(df) " " r(wudf_r)
quietly estat overid
display %9.7f r(sargan) " " %9.7f r(basmann) " " r(df)
display "=== what is not there ==="
* as many instruments as instrumented variables: nothing to test (Stata's 498, from v1.6.116)
quietly ivregress 2sls employed population (gnp = unemployed)
capture noisily estat overid
display _rc
* small changes the standard errors, not these tests
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), small
quietly estat endogenous
display %9.7f r(durbin) " " %9.7f r(wu)
* after vce(robust): Stata's robust tests (v1.6.116; its numbers: 1.1230072, 1.0313378, 6.2729783)
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(robust)
estat endogenous
display %9.7f r(r_score) " " %9.7f r(p_r_score) " " %9.7f r(regF) " " %9.7f r(p_regF) " " r(regFdf_n) " " r(regFdf_d)
estat overid
display %9.7f r(score) " " %9.7f r(p_score) " " r(df)
capture noisily estat firststage
display _rc
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(cluster year)
capture noisily estat endogenous
display _rc
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp)
capture noisily estat endogenous gnp
display _rc
capture noisily estat vif
display _rc
quietly regress employed gnp unemployed armedforces
capture noisily estat overid
display _rc
display "=== after regress: the decomposition, durbinalt, and after weights ==="
estat imtest
* Stata: 6.8019728 9  1.6863367 3  2.0812167 1  10.569526 13
display %9.5f r(chi2_h) " " r(df_h) " " %9.5f r(chi2_s) " " r(df_s) " " %9.5f r(chi2_k) " " r(df_k) " " %9.4f r(chi2_t) " " r(df_t)
quietly regress employed gnp unemployed armedforces [aweight = population]
quietly estat hettest
* Stata: 2.4466946, iid 1.5680566, dwatson 0.90199533
display %9.7f r(chi2) " " r(df)
quietly estat hettest, iid
display %9.7f r(chi2)
quietly estat dwatson
display %10.8f r(dw)
capture noisily estat imtest
display _rc
quietly regress employed gnp unemployed armedforces, vce(robust)
capture noisily estat archlm
display _rc
sysuse nile, clear
tsset year
quietly regress flow L.flow L2.flow
estat durbinalt, lags(1 2)
matrix a = r(chi2)
* Stata, one lag: 0.6197889
display %9.7f a[1,1] " " %9.7f a[1,2]
quietly estat durbinalt, small lags(1 2)
matrix a = r(F)
matrix b = r(df_r)
display %9.7f a[1,1] " " %9.7f a[1,2] " " b[1,1] " " b[1,2]
