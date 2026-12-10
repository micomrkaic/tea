* 87_estimation_fixes — ivregress, areg, predict, percentiles, recode, egen.
sysuse grunfeld, clear
gen t = year - 1935
* exogenous regressors written after the parenthesis used to be dropped
quietly ivregress 2sls invest t (value = capital)
display "t before the group: b[t]=" round(_b[t], 1e-6) " b[value]=" round(_b[value], 1e-8)
quietly ivregress 2sls invest (value = capital) t
display "t after the group:  b[t]=" round(_b[t], 1e-6) " b[value]=" round(_b[value], 1e-8)
* a missing instrument drops the row (it used to stop the command)
gen z2 = capital
replace z2 = . in 5
quietly ivregress 2sls invest (value = z2)
display "missing instrument: N=" e(N)
capture noisily ivregress 2sls invest (value = capital) [aweight=t+1]
display "ivregress with weights: rc=" _rc
* areg takes vce() as well as robust and cluster()
quietly areg invest value, absorb(firm) cluster(year)
local se1 = _se[value]
quietly areg invest value, absorb(firm) vce(cluster year)
display "areg vce(cluster) = cluster(): " (abs(_se[value] - `se1') < 1e-12) "   se=" round(_se[value], 1e-8)
capture noisily areg invest value, absorb(firm) vce(bootstrap)
display "areg vce(bootstrap): rc=" _rc
* predict honours if and in
quietly regress invest value capital
predict yh if firm == 1
count if yh < .
predict r2 in 1/5, residuals
count if r2 < .
* percentiles: one definition everywhere (a data value or a midpoint)
summarize invest, detail
tabstat invest, statistics(p25 p50 p75 iqr)
egen q1 = pctile(invest), p(25)
egen iq = iqr(invest)
display "egen pctile p(25) = " q1[1] "   iqr = " iq[1]
capture noisily egen bad = nosuchfn(invest)
display "unknown egen function: rc=" _rc
* recode: min, max and missing codes are read, not turned into 0
gen c = invest
recode c (min/50 = 1) (50/500 = 2) (500/max = 3)
tabulate c
gen d = firm
recode d (1 = .a) (2/max = 0)
count if d == .a
capture noisily recode d (1 = banana)
display "recode with an unreadable value: rc=" _rc
recode firm (1 = 100) if year == 1935, gen(f2)
count if f2 < .
recode firm (1 = 100) if year == 1935, gen(f3) copyrest
count if f3 < .
