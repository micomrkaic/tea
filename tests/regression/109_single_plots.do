* 109_single_plots
* v1.6.101: scatter, line and histogram are drawn by the twoway code and
* take its options; several y variables; plots joined by ||; lfit and
* qfit; a line joins its points in the order of the data unless sort;
* the histogram has Stata's bins and options and leaves r() results.
* Until then: one y variable, title() xtitle() ytitle() saving(), and
* every other option passed over without a word.
sysuse grunfeld, clear
keep if firm <= 3
keep firm year invest
quietly reshape wide invest, i(year) j(firm)
label variable invest1 "General Motors"
quietly tsset year
save /tmp/t109.dta, replace

display "=== 1. scatter and line with twoway's options ==="
scatter invest1 invest2 year, msymbol(Oh D) mcolor(navy cranberry) title("Two y variables") subtitle("a subtitle") ///
    xline(1945, lpattern(dash)) legend(order(1 "GM" 2 "Second") position(11)) saving(/tmp/t109.svg, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<circle") > 0
display "hollow circles (20 and the key): " r(N)
quietly count if strpos(v1, "<polygon") > 0 & strpos(v1, "#c10534") > 0
display "diamonds in cranberry (20 and the key): " r(N)
quietly count if strpos(v1, ">Two y variables<") + strpos(v1, ">a subtitle<") + strpos(v1, ">GM<") + strpos(v1, ">Second<") > 0
display "title without its quotes, subtitle, two legend texts: " r(N)
quietly count if strpos(v1, "stroke-dasharray") > 0
display "the dashed xline: " r(N)
quietly count if strpos(v1, ">Year<") > 0
display "x title, the variable's label: " r(N)
use /tmp/t109.dta, clear
line invest1 invest2 D.invest3 year, lcolor(navy maroon forest_green) lpattern(solid dash) lwidth(thick) saving(/tmp/t109.svg, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<polyline") > 0
display "three lines: " r(N)
quietly count if strpos(v1, "<polyline") > 0 & strpos(v1, "stroke-dasharray") > 0
display "one of them dashed: " r(N)
quietly count if strpos(v1, ">General Motors<") + strpos(v1, ">invest2<") + strpos(v1, ">D.invest3<") > 0
display "legend: label, name, operator: " r(N)

display "=== 2. the order of the data, and sort ==="
use /tmp/t109.dta, clear
gsort -year
line invest1 year, saving(/tmp/t109.svg, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "points=" + char(34) + "592.50") > 0
display "the line begins at the right, with the last year: " r(N)
use /tmp/t109.dta, clear
gsort -year
line invest1 year, sort saving(/tmp/t109.svg, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "points=" + char(34) + "592.50") > 0
display "with sort it begins at the right: " r(N)
quietly count if strpos(v1, "points=" + char(34) + "70.00") > 0
display "and at the left: " r(N)

display "=== 3. plots joined by ||, fits, in ==="
use /tmp/t109.dta, clear
scatter invest1 invest2 if year > 1936 || lfit invest1 invest2 if year > 1936, lcolor(cranberry) || qfit invest1 invest2, lpattern(dash) ||, title("Fits") saving(/tmp/t109.svg, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<polyline") > 0
display "two fitted lines: " r(N)
quietly count if strpos(v1, ">Fitted values<") > 0
display "their keys: " r(N)
quietly count if strpos(v1, "<circle") > 0
display "points of the scatter (18 and the key): " r(N)
use /tmp/t109.dta, clear
twoway scatter invest1 invest2 in 1/10 || line invest1 invest2 in 5/l, sort
twoway (scatter invest1 invest2) (lfit invest1 invest2) in 1/12, name(g109, replace)
graph twoway (line invest1 year), name(g109b, replace)
graph dir
* a fit is the regression's
quietly regress invest1 invest2
scalar b0 = _b[_cons] + _b[invest2]*200
twoway (lfit invest1 invest2), saving(/tmp/t109.svg, replace) ylabel(0(500)1500) xlabel(200(100)700)
display %9.4f b0

display "=== 3b. tsline, dates on the axis, an option of the graph inside a plot ==="
clear
set obs 24
generate q = tq(2019q4) + _n
format q %tq
generate y = sin(_n/3)
generate z = cos(_n/3)
capture noisily tsline y
display "rc = " _rc
quietly tsset q
tsline y z if q >= tq(2021q1), lpattern(solid dash) ttitle("Quarter") tline(250) saving(/tmp/t109.svg, replace)
twoway (tsline y) (scatter z q, xline(245)) in 1/20, name(g109c, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<polyline") > 0
display "two lines: " r(N)
quietly count if strpos(v1, ">Quarter<") > 0
display "ttitle() is the x title: " r(N)
quietly count if strpos(v1, "q1<") + strpos(v1, "q2<") + strpos(v1, "q3<") + strpos(v1, "q4<") > 0
display "ticks written as quarters: " (r(N) > 2)
use /tmp/t109.dta, clear
twoway (line invest1 year, xline(1945) yline(800)), saving(/tmp/t109.svg, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<line") > 0 & strpos(v1, "stroke=" + char(34) + "#") > 0 & strpos(v1, "#e0e0e0") == 0 & strpos(v1, "#333") == 0
display "reference lines from inside the plot: " (r(N) >= 2)
use /tmp/t109.dta, clear

display "=== 4. what is not drawn is named; what is wrong is an error ==="
scatter invest1 invest2, jitter(2) connect(l)
line invest1 year, recast(bar) text(1 1 "x") caption("c") yaxis(2) scheme(s1mono)

display "=== 4b. weights: the size of a marker, and the fit ==="
* the fitted line of lfit [aweight] is the weighted regression's: its
* two ends, read back from the picture, against regress
scatter invest1 invest2 [aweight=invest3], msymbol(Oh) saving(/tmp/t109.svg, replace)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<circle") > 0 & strpos(v1, "r=" + char(34) + "14" + char(34)) > 0
display "one marker of the largest size: " r(N)
quietly count if strpos(v1, "<circle") > 0 & strpos(v1, "r=" + char(34) + "14" + char(34)) == 0 & strpos(v1, "r=" + char(34) + "3" + char(34)) == 0
display "the others of other sizes: " r(N)
use /tmp/t109.dta, clear
twoway (scatter invest1 invest2 [aw=invest3]) (lfit invest1 invest2 [aw=invest3]) (lfit invest1 invest2), saving(/tmp/t109.svg, replace)
twoway (scatter invest1 invest2 [aweight=invest3]) (lfit invest1 invest2 [aweight=invest3]), name(g109w, replace)
scatter invest1 invest2 [fw=year] || lfit invest1 invest2 [pw=invest3]
* v1.6.103, from Stata's answers (run 28): a weight after the plots of
* twoway is an error; a line takes a weight and is drawn as without; a
* marker with a negative weight is left out, and the graph is drawn
capture noisily twoway (scatter invest1 invest2) (lfit invest1 invest2) [aweight=invest3]
display "rc = " _rc
capture noisily line invest1 year [aweight=invest3]
display "rc = " _rc
capture noisily tsline invest1 [aweight=invest3]
display "rc = " _rc
capture noisily scatter invest1 invest2 [w=invest3] || lowess invest1 invest2 [aw=invest3]
display "rc = " _rc
capture noisily scatter invest1 invest2 [iweight=invest3]
display "rc = " _rc
quietly count if invest3 >= 60
display "rows with a weight that is not negative: " r(N)
capture noisily scatter invest1 invest2 [aweight=invest3-60]
display "rc = " _rc
capture noisily twoway (lfit invest1 invest2 [aweight=invest3-60])
display "rc = " _rc
line invest1 year || scatter invest2 year [aweight=invest3]
* too few variables is 102, a string variable 109, as in Stata
capture noisily scatter invest1
display "rc = " _rc
generate str2 sv = "a"
capture noisily scatter invest1 sv
display "rc = " _rc
capture noisily histogram sv
display "rc = " _rc
capture noisily histogram invest1 invest2
display "rc = " _rc
drop sv
capture noisily line invest1 nosuch
display "rc = " _rc
capture noisily twoway (spike invest1 year)
display "rc = " _rc
capture noisily scatter invest1 year in 30/40
display "rc = " _rc

display "=== 5. histogram ==="
sysuse grunfeld, clear
histogram invest
display r(N) " " r(bin) " " %9.4f r(width) " " r(start) " " r(min) " " r(max) " " r(area)
histogram invest in 1/45
display r(bin)
histogram invest, bin(8) frequency normal title("Investment") subtitle("eight bins") color(emidblue) xline(500) saving(/tmp/t109.svg, replace)
display r(bin) " " %9.4f r(width) " " %12.4f r(area)
quietly import delimited using /tmp/t109.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<rect") > 0 & strpos(v1, "#7b92a8") > 0
display "eight bars in the color asked for: " r(N)
quietly count if strpos(v1, "<polyline") > 0
display "the normal curve: " r(N)
quietly count if strpos(v1, ">Investment<") + strpos(v1, ">eight bins<") + strpos(v1, ">Frequency<") > 0
display "title, subtitle, y title: " r(N)
sysuse grunfeld, clear
histogram invest, width(100) start(0) percent
display r(bin) " " r(width) " " r(start) " " r(area)
histogram year, discrete fraction
display r(bin) " " r(width) " " r(start) " " r(area)
generate half = year/2
histogram half, discrete
display r(bin) " " r(width) " " r(start)
histogram invest if firm == 1, bins(5) freq name(h109, replace)
display r(N) " " r(bin)
* the short name, with options
hist invest, bin(7) percent color(maroon)
display r(bin)
quietly xtset firm year
* Stata's histogram takes no time-series operator (101, run 28)
capture noisily histogram D.invest, bin(6)
display "rc = " _rc
generate dinv = D.invest
histogram dinv, bin(6)
display r(N)
twoway__histogram_gen invest, bin(8) frequency gen(hh hx) display
display r(N) " " r(bin) " " %9.4f r(width) " " %12.4f r(area)
list hh hx in 1/3
quietly count if hh < .
display "rows with a bin: " r(N)
capture noisily histogram invest if firm == 1 [fweight=year]
display "rc = " _rc
capture noisily histogram invest, bin(8) width(100)
display "rc = " _rc
capture noisily histogram invest, start(100)
display "rc = " _rc
capture noisily histogram invest, frequency percent
display "rc = " _rc
capture noisily histogram invest, discrete bin(4)
display "rc = " _rc
capture noisily histogram invest value
display "rc = " _rc
capture noisily histogram invest if firm > 99
display "rc = " _rc
generate str3 s = "a"
capture noisily histogram s
display "rc = " _rc
histogram invest, horizontal kdenopts(gaussian)
capture erase /tmp/t109.svg
capture erase /tmp/t109.dta
capture erase g109.svg
capture erase g109b.svg
capture erase g109c.svg
capture erase g109w.svg
capture erase h109.svg
