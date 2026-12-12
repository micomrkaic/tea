* 86_results — stored results belong to the command that made them.
* Before v1.6.65: _b[x] of an earlier model survived a later one, r()
* results piled up, summarize ..., detail stored no percentiles, ttest
* stored nothing, an unset r() printed its own name, and the tail of
* floor(mean) was read as r(mean).
sysuse grunfeld, clear
quietly regress invest value capital
display "_b[capital] after the first model:  " round(_b[capital], 1e-6)
quietly regress invest value if firm == 1
* the first model's coefficient is gone: asking for it is an error
* (111, v1.6.87; it was a missing value until then)
capture display _b[capital]
display "_b[capital] after the second model: rc = " _rc "   e(N) = " e(N)
quietly summarize invest, detail
display "detail: p25=" r(p25) " p50=" r(p50) " p75=" r(p75) " skew=" round(r(skewness), 1e-6) " kurt=" round(r(kurtosis), 1e-6)
display "        Var=" round(r(Var), 1e-4) " sum_w=" r(sum_w)
quietly summarize value
display "after a plain summarize: r(p50) = " r(p50) "   r(N) = " r(N)
quietly summarize invest value
display "two variables: r(mean) is the last one's: " round(r(mean), 1e-4)
quietly ttest invest == 100
display "ttest: t=" round(r(t), 1e-6) " df=" r(df_t) " p=" round(r(p), 1e-6) " se=" round(r(se), 1e-6) " N=" r(N_1)
display "       r(mean) from the summarize before it: " r(mean)
display "an r() nobody stored: " r(nosuch)
* a function name ending in r or e is not r() or e()
gen mean = 2.7
quietly summarize invest
gen fl = floor(mean)
display "floor(mean) with r(mean) set: " fl[1]
* quietly is quiet whatever the command
quietly ttest invest == 100
quietly tabulate firm
display "(nothing printed between these two lines)"
* capture noisily shows the output and keeps the return code
capture noisily display "shown"
capture noisily nosuchcommand
display "rc=" _rc
quietly {
    display "hidden"
    noisily display "shown from inside quietly { }"
}
