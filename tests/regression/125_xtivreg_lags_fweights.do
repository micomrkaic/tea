* v1.6.116: xtivreg reads time-series operators, and the exogenous
* regressors written after the parentheses (they were not read, and
* nothing was said); estat vif and ovtest after frequency weights.
sysuse grunfeld, clear
xtset firm year
generate double lv = L.value
display "=== a lagged instrument ==="
xtivreg invest (value = L.value) capital, fe
scalar b1 = _b[value]
quietly xtivreg invest capital (value = lv), fe
display "the same as with the lag made by hand: " (abs(b1 - _b[value]) < 1e-12) " " e(N)
display "=== the regressors after the parentheses ==="
quietly xtivreg invest capital (value = lv), fe
scalar bc = _b[capital]
quietly xtivreg invest (value = lv) capital, fe
display "before or after is the same model: " (abs(bc - _b[capital]) < 1e-12)
quietly xtivreg invest (value = lv), fe
display "and not the model without it: " (abs(b1 - _b[value]) > 0.01)
display "=== operators everywhere ==="
quietly xtivreg invest L.capital (value = L.value L2.value), fe
display e(N) " " %9.6f _b[value] " " %9.6f _b[L.capital]
describe, short
capture noisily xtivreg invest (value = L.nosuch) capital, fe
display _rc
capture noisily xtivreg invest (value = lv) (capital = lv), fe
display _rc
display "=== estat after frequency weights ==="
sysuse longley, clear
generate int fw = round(population)
quietly regress employed gnp unemployed armedforces [fweight = fw]
quietly estat vif
* Stata: 3.11183
display %9.5f r(vif_1) " " %9.5f r(vif_2) " " %9.5f r(vif_3)
quietly estat ovtest
* Stata: F(3, 1871) = 1163.7706 (tea 1163.7688: the digits of this test, see v1.6.114)
display %9.2f r(F) " " r(df) " " r(df_r)
* the rows written out are the same regression
expand fw
quietly regress employed gnp unemployed armedforces
quietly estat vif
display %9.5f r(vif_1)
quietly estat ovtest
display %9.2f r(F) " " r(df) " " r(df_r)
