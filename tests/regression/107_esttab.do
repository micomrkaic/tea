* 107_esttab
* v1.6.97: eststo, estpost tabstat, estadd matrix, esttab with cells()
* (the estout package, for a table of summary statistics); a matrix
* times or divided by a number; a matrix named through a macro;
* import delimited, delimiter() varnames(nonames) stringcols(_all).
display "=== 1. a matrix and a number ==="
sysuse grunfeld, clear
quietly regress invest value capital
matrix b = e(b)
matrix h = b / 2
matrix t = 3 * b
matrix u = e(b) * 10
local k 4
tempname C
matrix `C' = e(b) / `k'
display %9.6f b[1,1] " " %9.6f h[1,1] " " %9.6f t[1,1] " " %9.5f u[1,1] " " %9.6f `C'[1,1] " " colsof(`C') " " rowsof(`C')
matrix z = b / 0
display z[1,1]
capture noisily matrix f = b * b
display "rc = " _rc
capture noisily matrix f = b - 1
display "rc = " _rc

display "=== 2. estpost tabstat, estadd, eststo ==="
capture which eststo
display "rc = " _rc
eststo clear
estpost tabstat invest value capital, statistics(mean sd count) columns(statistics)
ereturn list
matrix m = e(mean)
matrix list m
display e(N) " [`e(cmd)'] [`e(subcmd)'] [`e(stats)'] [`e(vars)']"
* the estimate of the regression is not the current one any more
capture noisily predict yh
display "rc = " _rc
tempname C
matrix `C' = e(count) / 20
capture noisily estadd matrix count = `C'
display "rc = " _rc
estadd matrix count = `C', replace
matrix cc = e(count)
display cc[1,1] " " cc[1,3]
eststo all
estpost tabstat invest value capital if firm <= 3, statistics(mean sd count) columns(statistics)
matrix `C' = e(count) / 20
quietly estadd matrix count = `C', replace
eststo big
quietly estpost tabstat invest value in 1/20, statistics(n mean median min max range sum variance cv semean p25 p75 iqr skewness kurtosis)
display "[`e(stats)']"
matrix p = e(p50)
matrix q = e(variance)
matrix s = e(skewness)
display %9.3f p[1,1] " " %12.3f q[1,2] " " %7.4f s[1,1]
eststo dir
* a variable with no observation on the rows chosen: its count is missing too
generate z = invest if firm > 5
quietly estpost tabstat invest z if firm <= 3, statistics(mean count)
matrix zc = e(count)
matrix zm = e(mean)
display zc[1,1] " " zc[1,2] " " zm[1,2]

display "=== 3. esttab ==="
esttab all big, cells("mean(fmt(2)) sd(fmt(2)) count(fmt(0))") label nostar nonumbers collabels("Mean" "SD" "Firms") mtitles("All firms" "First three") refcat(invest "Flows" value "Stocks", nolabel) title("Table 1. Summary") note("Notes. One." " Two.")
esttab all big using /tmp/tea_reg107.tsv, replace tab cells("mean(fmt(2)) sd(fmt(2)) count(fmt(0))") label nostar nonumbers collabels("Mean" "SD" "Firms") mtitles("All" "Big") refcat(invest "Flows" value "Stocks", nolabel)
type /tmp/tea_reg107.tsv
esttab all big using /tmp/tea_reg107.csv, replace cells("mean(fmt(%9.1f)) sd count")
type /tmp/tea_reg107.csv
esttab all, cells(mean(fmt(1)) sd(fmt(3))) noobs
esttab, cells("mean(fmt(2) label(Average))") nonumbers nomtitles
esttab all big using /tmp/tea_reg107.rtf, replace cells("mean(fmt(2)) sd(fmt(2)) count(fmt(0))") label nonumbers title("Table 1. Summary") note("Notes.")
capture noisily esttab all big using /tmp/tea_reg107.tsv, tab cells(mean)
display "rc = " _rc
capture noisily esttab all
display "rc = " _rc
capture noisily esttab nosuch, cells(mean)
display "rc = " _rc
capture noisily esttab all, cells(nosuch)
display "rc = " _rc
capture noisily esttab all, cells(mean(star))
display "rc = " _rc
capture noisily esttab all using /tmp/tea_reg107.tex, cells(mean)
display "rc = " _rc
capture noisily esttab all, cells(mean) keep(invest)
display "rc = " _rc
capture noisily estadd scalar x = 1
display "rc = " _rc
capture noisily estpost summarize invest
display "rc = " _rc
capture noisily estpost tabstat invest, by(firm)
display "rc = " _rc

display "=== 4. the table read back: import delimited ==="
import delimited using /tmp/tea_reg107.tsv, delimiter(tab) varnames(nonames) stringcols(_all) clear
describe
list v1 v2 v3 v4 in 1/4, noobs
import delimited using /tmp/tea_reg107.csv, varnames(nonames) clear
describe
capture noisily import delimited using /tmp/tea_reg107.csv, varnames(3) clear
display "rc = " _rc
capture noisily import delimited using /tmp/tea_reg107.csv, stringcols(1 2) clear
display "rc = " _rc
capture noisily import delimited using /tmp/tea_reg107.csv, delimiter(ab) clear
display "rc = " _rc
capture erase /tmp/tea_reg107.tsv
capture erase /tmp/tea_reg107.csv
capture erase /tmp/tea_reg107.rtf

display "=== 5. eststo with models ==="
sysuse grunfeld, clear
eststo clear
eststo m1: quietly regress invest value capital
eststo: quietly regress invest value
quietly regress invest capital
eststo m3
eststo dir
estimates table m1 est1 m3
eststo clear
eststo dir
capture noisily eststo 9x
display "rc = " _rc
