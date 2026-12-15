* 113_legend_ranges_axis2
* v1.6.105: the legend outside the plot, where Stata puts it, and inside
* with ring(0); the range plots rarea, rline, rcap, rspike, rbar; a
* second y axis; the short names of options (lw, lp, ysc, xli, leg ...);
* graph save and graph combine of saved graphs; graph export of a format
* tea does not write.  Until then: a legend inside the plot at the top
* left, the range plots and yaxis() named in the warning, the short
* names not drawn, graph save and .emf errors.
sysuse grunfeld, clear
keep if firm == 1
generate lo = invest - 100
generate hi = invest + 100

display "=== 1. the legend: under the plot, and the plot shorter for it ==="
twoway (line invest year) (line capital year), saving(/tmp/t113.svg, replace)
quietly import delimited using /tmp/t113.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
* the frame of the plot, and the box of the legend below it
list v1 if strpos(v1, `"fill="none" stroke="black""') > 0
list v1 if strpos(v1, `"fill-opacity="0.85""') > 0

sysuse grunfeld, clear
keep if firm == 1
generate lo = invest - 100
generate hi = invest + 100
display "=== 2. legend(pos(8) ring(0) col(1)): inside, bottom left, one column ==="
twoway (line invest year) (line capital year), leg(pos(8) ring(0) col(1)) saving(/tmp/t113.svg, replace)
quietly import delimited using /tmp/t113.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
list v1 if strpos(v1, `"fill="none" stroke="black""') > 0
list v1 if strpos(v1, `"fill-opacity="0.85""') > 0

sysuse grunfeld, clear
keep if firm == 1
generate lo = invest - 100
generate hi = invest + 100
display "=== 3. legend(pos(3)): at the right; legend(pos(12)): above ==="
twoway (line invest year) (line capital year), legend(pos(3) cols(1)) saving(/tmp/t113.svg, replace)
twoway (line invest year) (line capital year), legend(pos(12) rows(1)) saving(/tmp/t113b.svg, replace)
quietly import delimited using /tmp/t113.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
list v1 if strpos(v1, `"fill="none" stroke="black""') > 0 | strpos(v1, `"fill-opacity="0.85""') > 0
quietly import delimited using /tmp/t113b.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
list v1 if strpos(v1, `"fill="none" stroke="black""') > 0 | strpos(v1, `"fill-opacity="0.85""') > 0

sysuse grunfeld, clear
keep if firm == 1
generate lo = invest - 100
generate hi = invest + 100
display "=== 4. the range plots ==="
twoway (rarea lo hi year, color(gs12)) (line invest year), saving(/tmp/t113.svg, replace)
twoway (rline lo hi year, lp(dash)) (rcap lo hi year) (rspike lo hi year) (rbar lo hi year if year > 1950, barw(.5))
capture noisily twoway (rarea lo year)
display _rc
capture noisily twoway (rcap lo hi invest year)
display _rc
capture noisily twoway (rarea lo hi year [aweight=invest])
display _rc
quietly import delimited using /tmp/t113.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
* the band: one polygon, 20 points up and 20 back
quietly count if strpos(v1, "<polygon") > 0
display "polygons " r(N)
quietly generate np = length(v1) - length(subinstr(v1, ",", "", .)) if strpos(v1, "<polygon") > 0
quietly summarize np
display "its points " r(max)
list v1 if strpos(v1, `"font-size="11">"') > 0

sysuse grunfeld, clear
keep if firm == 1
display "=== 5. a second y axis ==="
twoway (line invest year) (scatter capital year, yaxis(2)), yti("Investment") ytitle("Capital", axis(2)) ///
    ylabel(0(1000)3000, axis(2)) ysc(r(0 2000)) saving(/tmp/t113.svg, replace)
quietly import delimited using /tmp/t113.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
list v1 if strpos(v1, `"text-anchor="start""') > 0
list v1 if strpos(v1, "Investment") > 0 | strpos(v1, "Capital<") > 0

sysuse grunfeld, clear
keep if firm == 1
display "=== 6. short names of options; the line patterns ==="
twoway (line invest year, lw(thick) lc(red) lp(longdash_dot)) (line capital year, lp(shortdash_dot) lc(blue)), ///
    xli(1945) yli(500) ti("T") sub("S") xti("X") ysc(r(-0.06(0.01)3000)) leg(off) saving(/tmp/t113.svg, replace)
twoway (line invest year, lp(nosuchpattern))
quietly import delimited using /tmp/t113.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, `"stroke-dasharray="12,4,2,4""') > 0
display "longdash_dot " r(N)
quietly count if strpos(v1, `"stroke-dasharray="4,3,2,3""') > 0
display "shortdash_dot " r(N)
quietly count if strpos(v1, `"fill-opacity="0.85""') > 0
display "legend boxes " r(N)
list v1 if strpos(v1, ">T<") > 0 | strpos(v1, ">S<") > 0 | strpos(v1, ">X<") > 0

sysuse grunfeld, clear
display "=== 7. by(): one legend for all the panels, under them ==="
twoway (scatter invest value) (lfit invest value) if firm <= 4, by(firm) saving(/tmp/t113.svg, replace)
quietly import delimited using /tmp/t113.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, `"fill-opacity="0.85""') > 0
display "legend boxes " r(N)

sysuse grunfeld, clear
keep if firm == 1
display "=== 8. graph save, graph combine of the saved graphs, export of other formats ==="
line invest year
graph save /tmp/t113_a, replace
line capital year
graph save /tmp/t113_b.gph, replace
capture noisily graph save /tmp/t113_b.gph
display _rc
graph combine /tmp/t113_a.gph /tmp/t113_b.gph, rows(2) cols(1)
capture noisily graph combine /tmp/t113_a.gph /tmp/nosuch.gph
display _rc
graph export /tmp/t113_c.emf, replace
capture noisily graph export /tmp/t113_c.emf
display _rc
graph export /tmp/t113_c.pdf, replace
capture confirm file /tmp/t113_c.svg
display _rc
erase /tmp/t113_a.svg
erase /tmp/t113_b.svg
erase /tmp/t113_c.svg
erase /tmp/t113.svg
erase /tmp/t113b.svg
