* 110_graphs_more
* v1.6.102: kdensity; histogram with fweights, kdensity, addlabels, gap();
* twoway's bar, area, histogram and kdensity plots; by(); graph bar and
* graph hbar; graph box names the options it does not draw.
* Until then each of these was an error or a name in the warning.
clear
input x w
1 1
2 2
4 1
end

display "=== 1. kdensity: the kernels at a point, against their formulas ==="
generate p = 2 in 1
kdensity x, kernel(gaussian) bwidth(1) at(p) generate(dg) nograph
display %9.6f dg[1] "  " %9.6f (normalden(1) + normalden(0) + normalden(2))/3
kdensity x, bwidth(1) at(p) generate(de) nograph
display %9.6f de[1] "  " %9.6f (0.75*(1-1/5) + 0.75 + 0.75*(1-4/5))/sqrt(5)/3
kdensity x, kernel(epan2) bwidth(3) at(p) generate(d2) nograph
display %9.6f d2[1] "  " %9.6f (0.75*(1-1/9) + 0.75 + 0.75*(1-4/9))/9
kdensity x, kernel(triangle) bwidth(3) at(p) generate(dt) nograph
display %9.6f dt[1] "  " %9.6f ((1-1/3) + 1 + (1-2/3))/9
kdensity x, kernel(rectangle) bwidth(1.5) at(p) generate(dr) nograph
display %9.6f dr[1] "  " %9.6f (0.5 + 0.5 + 0)/4.5
kdensity x, kernel(biweight) bwidth(3) at(p) generate(db) nograph
display %9.6f db[1] "  " %9.6f (15/16)*((1-1/9)^2 + 1 + (1-4/9)^2)/9
kdensity x, kernel(parzen) bwidth(3) at(p) generate(dp) nograph
display %9.6f dp[1] "  " %9.6f ((4/3 - 8/9 + 8/27) + 4/3 + 8*(1/3)^3/3)/9
kdensity x, kernel(cosine) bwidth(4) at(p) generate(dc) nograph
display %9.6f dc[1] "  " %9.6f ((1+cos(2*_pi/4)) + 2 + 0)/12
* frequency weights are the rows again
kdensity x [fweight=w], kernel(gaussian) bwidth(1) at(p) generate(dw) nograph
display %9.6f dw[1] "  " %9.6f (normalden(1) + 2*normalden(0) + normalden(2))/4
display "`r(kernel)' " r(bwidth) " " r(n) " " %9.6f r(scale)

display "=== 2. kdensity: the default width, the points, the picture ==="
clear
set obs 10
generate x = _n
kdensity x, generate(gx gd)
display %9.6f r(bwidth) "  " %9.6f 0.9*sqrt(55/6)/10^0.2 "  n = " r(n) "  `r(kernel)'"
display %9.5f gx[1] " " %9.5f gx[10] "   (1 less the width, 10 plus it)"
quietly count if gd < .
display "points kept: " r(N)
sysuse grunfeld, clear
kdensity invest, normal kernel(gauss) n(80) title("K") saving(/tmp/t110.svg, replace)
display r(n) " `r(kernel)'"
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<polyline") > 0
display "the density and the normal curve: " r(N)
quietly count if strpos(v1, "kernel = gaussian, bandwidth = ") > 0
display "the note names the kernel and the width: " r(N)
sysuse grunfeld, clear
capture noisily kdensity invest, kernel(nosuch)
display "rc = " _rc
capture noisily kdensity invest value
display "rc = " _rc
capture noisily kdensity invest, bwidth(-1)
display "rc = " _rc
capture noisily kdensity invest if firm > 99
display "rc = " _rc
capture noisily kdensity invest [pweight=firm]
display "rc = " _rc
capture noisily kdensity invest, generate(year d)
display "rc = " _rc
capture noisily kdensity invest, n(500) generate(a b) nograph
display "rc = " _rc
kdensity invest [aweight=capital], nograph
display %9.4f r(bwidth)

display "=== 3. histogram: fweights, kdensity, addlabels, gap() ==="
clear
input x w
1 3
2 1
3 2
6 4
end
histogram x [fweight=w], bin(5) frequency addlabels gap(20) saving(/tmp/t110.svg, replace)
display r(N) " " r(bin) " " r(width) " " r(area)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<rect") > 0 & strpos(v1, "#1f4e79") > 0
display "bars: " r(N)
quietly count if strpos(v1, "font-size=" + char(34) + "10" + char(34) + ">3<") + strpos(v1, "font-size=" + char(34) + "10" + char(34) + ">4<") > 0
display "bars labeled 3 and 4 (the weights): " r(N)
clear
input x w
1 3
2 1.5
end
capture noisily histogram x [fweight=w]
display "rc = " _rc
sysuse grunfeld, clear
histogram invest, kdensity normal saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<polyline") > 0
display "the normal curve and the kernel density: " r(N)

display "=== 4. twoway: bar, area, histogram, kdensity ==="
sysuse grunfeld, clear
keep if firm == 2
twoway (bar invest year, barwidth(.6) color(emidblue)) (area capital year, color(gs10) sort) (line value year), saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<rect") > 0 & strpos(v1, "#7b92a8") > 0
display "bars, and their key: " r(N)
quietly count if strpos(v1, "<polygon") > 0
display "the area: " r(N)
sysuse grunfeld, clear
twoway (histogram invest, bin(10) color(emidblue)) (kdensity invest, lcolor(cranberry)) (kdensity invest, kernel(gaussian) bwidth(60) lpattern(dash)), name(g110a, replace)
twoway (bar invest year if firm == 1, base(400)) (scatter invest year if firm == 1)
twoway histogram invest, frequency || kdensity invest
capture noisily twoway (histogram invest value)
display "rc = " _rc
capture noisily twoway (kdensity invest [pweight=firm])
display "rc = " _rc
capture noisily twoway (bar invest year [aweight=firm])
display "rc = " _rc

display "=== 5. by() ==="
sysuse grunfeld, clear
generate big = firm <= 3
label define big 0 "Small" 1 "Big"
label values big big
generate str1 half = cond(year < 1945, "a", "b")
scatter invest value if firm <= 4, by(firm) saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<svg x=") > 0
display "panels: " r(N)
quietly count if strpos(v1, "Graphs by Firm number") > 0
display "the note of by(): " r(N)
quietly count if strpos(v1, ">7000<") > 0
display "every panel on the axis of all (a tick of 7000 in each): " r(N)
sysuse grunfeld, clear
generate big = firm <= 3
label define big 0 "Small" 1 "Big"
label values big big
generate str1 half = cond(year < 1945, "a", "b")
scatter invest value if firm <= 4, by(firm, rescale note("")) saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, ">7000<") > 0
display "with rescale, panels that still need a tick of 7000: " r(N)
quietly count if strpos(v1, "Graphs by") > 0
display "note(" char(34) char(34) "): " r(N)
sysuse grunfeld, clear
generate big = firm <= 3
label define big 0 "Small" 1 "Big"
label values big big
generate str1 half = cond(year < 1945, "a", "b")
twoway (scatter invest value) (lfit invest value), by(big half, total cols(5) title("Four groups and all")) saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<svg x=") > 0
display "panels with total: " r(N)
quietly count if strpos(v1, ">Small, a<") + strpos(v1, ">Big, b<") + strpos(v1, ">Total<") + strpos(v1, ">Four groups and all<") > 0
display "titles from the value labels, Total, and the title of by(): " r(N)
quietly count if strpos(v1, ">Fitted values<") > 0
display "one legend, in the first panel: " r(N)
sysuse grunfeld, clear
histogram invest if firm <= 3, by(firm) frequency
display r(bin) " " %9.4f r(width)
line invest year if firm <= 6, by(firm, rows(2) xrescale missing) name(g110b, replace)
capture noisily scatter invest value, by(nosuch)
display "rc = " _rc
capture noisily scatter invest value, by(year invest)
display "rc = " _rc
capture noisily scatter invest value if firm > 99, by(firm)
display "rc = " _rc

display "=== 6. graph bar, graph hbar ==="
sysuse grunfeld, clear
generate decade = 10*floor(year/10)
generate big = firm <= 3
label define big 0 "Small firms" 1 "Big firms"
label values big big
quietly summarize invest if decade == 1930
local m30 : display %7.2f r(mean)
quietly summarize capital if decade == 1950
local c50 : display %7.2f r(mean)
display "means, from summarize: `m30' `c50'"
graph bar invest capital, over(decade) blabel(bar, format(%7.2f)) title("Two variables") saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, ">" + strtrim("`m30'") + "<") + strpos(v1, ">" + strtrim("`c50'") + "<") > 0
display "the same two numbers over their bars: " r(N)
quietly count if strpos(v1, "<rect") > 0 & strpos(v1, "fill-opacity=" + char(34) + "0.85") > 0
display "six bars and two keys: " r(N)
quietly count if strpos(v1, ">mean of invest<") + strpos(v1, ">mean of capital<") > 0
display "the legend: " r(N)
sysuse grunfeld, clear
generate decade = 10*floor(year/10)
generate big = firm <= 3
label define big 0 "Small firms" 1 "Big firms"
label values big big
quietly summarize invest if decade == 1940 & big == 1, detail
local med : display %6.1f r(p50)
graph bar (median) invest, over(decade) over(big) blabel(bar, format(%6.1f)) saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, ">" + strtrim("`med'") + "<") > 0
display "a median, as summarize has it: " r(N)
quietly count if strpos(v1, ">Small firms<") + strpos(v1, ">Big firms<") + strpos(v1, ">median of invest<") > 0
display "the outer categories and the title of the axis: " r(N)
sysuse grunfeld, clear
generate decade = 10*floor(year/10)
graph bar, over(decade) blabel(bar) saving(/tmp/t110.svg, replace)
quietly import delimited using /tmp/t110.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, ">25<") + strpos(v1, ">50<") > 0
display "no variable: the percent of the rows (25, 50, 25): " (r(N) >= 3)
sysuse grunfeld, clear
generate decade = 10*floor(year/10)
graph bar (count) invest, over(decade) blabel(bar)
graph hbar (sum) invest if firm <= 5, over(firm) asyvars over(decade) stack name(g110c, replace)
graph hbar (mean) invest (sd) invest (p90) invest, over(firm, relabel(1 "General Motors")) legend(label(2 "spread")) yline(300) ylabel(0(250)1000)
graph bar invest capital, over(firm) percentages stack bar(1, color(navy)) bar(2, color(gs10)) legend(off)
graph bar invest, over(firm) exclude0 bargap(10) by(decade)
capture noisily graph bar (bogus) invest, over(firm)
display "rc = " _rc
capture noisily graph bar invest, over(nosuch)
display "rc = " _rc
capture noisily graph bar invest nosuch
display "rc = " _rc
capture noisily graph bar (percent) invest
display "rc = " _rc
capture noisily graph bar invest value, over(firm) asyvars
display "rc = " _rc
capture noisily graph bar invest if firm > 99, over(firm)
display "rc = " _rc
graph combine g110a g110b g110c, cols(3)

display "=== 7. graph box names what it does not draw ==="
generate big = firm <= 3
graph box invest, over(big) ytitle("x") by(decade)
graph dir
capture erase /tmp/t110.svg
capture erase g110a.svg
capture erase g110b.svg
capture erase g110c.svg
