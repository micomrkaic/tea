* v1.6.114: estat after regress, as Stata's run 37 showed it: vif and
* ovtest after analytic weights; hettest and bgodfrey refused after
* robust or clustered standard errors; White's test.
sysuse longley, clear
tsset year
display "=== after analytic weights ==="
quietly regress employed gnp unemployed armedforces [aweight = population]
estat vif
* Stata: 3.10689
display %9.5f r(vif_1) " " %9.5f r(vif_2) " " %9.5f r(vif_3) " `r(name_1)'"
quietly estat ovtest
* Stata: 5.59605 (tea 5.596058: the sixth digit of this test is Stata's arithmetic)
display %9.4f r(F) " " r(df) " " r(df_r)
* weights that are all the same are no weights
generate byte one = 7
quietly regress employed gnp unemployed armedforces [aweight = one]
quietly estat vif
scalar v1 = r(vif_1)
quietly estat ovtest
scalar f1 = r(F)
quietly regress employed gnp unemployed armedforces
quietly estat vif
display "constant weights change nothing: " (abs(v1 - r(vif_1)) < 1e-9)
quietly estat ovtest
display "nor for ovtest: " (abs(f1 - r(F)) < 1e-7)
* the others are not built after weights; frequency weights not at all
quietly regress employed gnp unemployed armedforces [aweight = population]
capture noisily estat hettest
display _rc
capture noisily estat dwatson
display _rc
generate int fw = round(population)
quietly regress employed gnp unemployed armedforces [fweight = fw]
capture noisily estat vif
display _rc
display "=== after robust and clustered standard errors ==="
quietly regress employed gnp unemployed armedforces, vce(robust)
capture noisily estat hettest
display _rc
capture noisily estat bgodfrey
display _rc
quietly estat ovtest
display %9.4f r(F)
quietly estat vif
display %9.5f r(vif_1)
quietly regress employed gnp unemployed armedforces, vce(cluster year)
capture noisily estat hettest
display _rc
display "=== White's test ==="
quietly regress employed gnp unemployed armedforces
estat imtest, white
display %9.4f r(chi2) " " r(df) " " %7.4f r(p)
capture noisily estat imtest
display _rc
* a dummy among the regressors: its square is dropped
sysuse nile, clear
tsset year
generate byte dam = year >= 1899
quietly regress flow L.flow dam
estat imtest, white
* Stata, for flow on L.flow L2.flow: 6.621423, 5
quietly regress flow L.flow L2.flow
quietly estat imtest, white
display %9.4f r(chi2) " " r(df)
* the constant's name in r() after uncentered, and 301 without a constant
quietly estat vif, uncentered
display "`r(name_1)' `r(name_2)' `r(name_3)'"
quietly regress flow L.flow L2.flow, noconstant
capture noisily estat vif
display _rc
