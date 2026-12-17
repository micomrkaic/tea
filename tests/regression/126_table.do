* v1.6.117: table, the one-way and two-way forms of Stata 17's command;
* and estat to Stata's numbers of run 40.
sysuse grunfeld, clear
generate byte big = value > 1000
generate str5 era = cond(year < 1945, "early", "late")
label define bigl 0 "small" 1 "big"
label values big bigl
display "=== frequencies ==="
table firm if firm <= 4
table big era
display r(N) " " r(r) " " r(c)
display "=== statistics ==="
table big, statistic(mean invest) statistic(sd invest) statistic(frequency) statistic(percent)
table big era, statistic(mean invest)
table big era, statistic(mean invest) statistic(median value) nformat(%9.2f)
table (big) (era), statistic(count invest) nototals
table () (era), statistic(mean invest value)
table big, statistic(p25 invest) statistic(q3 invest) statistic(iqr invest) statistic(total invest) nformat(%9.1f p25 q3)
* a cell of the table is the statistic of that cell
quietly summarize invest if big == 1 & era == "late"
display %9.0g r(mean)
quietly summarize value if big == 0 & era == "early", detail
display %9.2f r(p50)
display "=== missing values ==="
replace big = . in 1/5
table big
table big, missing
display "=== what is not there ==="
capture noisily table big era firm
display _rc
capture noisily table (big firm)
display _rc
capture noisily table big, statistic(skewness invest)
display _rc
capture noisily table big, contents(mean invest)
display _rc
capture noisily table big, statistic(mean era)
display _rc
capture noisily table nosuch
display _rc
display "=== estat, to Stata's numbers of run 40 ==="
sysuse longley, clear
tsset year
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(robust)
quietly estat firststage
matrix s = r(singleresults)
* Stata: 13.805629, .00068946194; eight columns, the eighth missing
display colsof(s) " " %9.6f s[1,4] " " %11.9f s[1,7] " " s[1,8]
quietly ivregress 2sls employed population (gnp = unemployed armedforces L.gnp), vce(cluster year)
quietly estat endogenous
* Stata: 1.0313378, .32707493, 1 and 14
display %9.7f r(regF) " " %9.8f r(p_regF) " " r(regFdf_n) " " r(regFdf_d)
capture noisily estat overid
display _rc
generate int fw = round(population)
quietly regress employed gnp unemployed armedforces [fweight = fw]
quietly estat hettest
* Stata: 287.7967259
display %11.7f r(chi2) " " r(df)
quietly regress employed gnp unemployed armedforces [aweight = population]
quietly estat bgodfrey
matrix a = r(chi2)
* Stata: 4.7024083 and, for archlm, 0.0215338
display %9.7f a[1,1]
quietly estat archlm
matrix a = r(arch)
display %9.7f a[1,1]
