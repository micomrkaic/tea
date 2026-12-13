* 108_twoway_options
* v1.6.100: twoway draws what it used to pass over without a word:
* subtitle(), legend(order() label() position()), the markers of
* connected and msymbol(), xline(), lwidth(), msize(), the format() and
* the value lists of xlabel() and ylabel(); the key of the legend is the
* variable's label.  An option it still does not draw is named in a
* warning.  The SVG is read back as text and looked into.
sysuse grunfeld, clear
keep if firm <= 3
keep firm year invest
quietly reshape wide invest, i(year) j(firm)
label variable invest1 "General Motors"
save /tmp/t108.dta, replace

display "=== 1. the options of the residual chart ==="
twoway (connected invest1 year, lcolor(navy)   mcolor(navy)   msymbol(O)) ///
       (connected invest2 year, lcolor(maroon) mcolor(maroon) msymbol(D)) ///
       (connected invest3 year, lcolor(forest_green) mcolor(forest_green) msymbol(T)), ///
       yline(0, lcolor(gs10) lpattern(dash)) ///
       xline(1945, lcolor(gs10) lpattern(dash)) ///
       ylabel(, angle(0) format(%6.1f) grid) ///
       xlabel(1935(5)1955, grid) ///
       title("Investment by firm") ///
       subtitle("Vertical line at 1945. Three firms.") ///
       legend(order(1 "Firm one" 2 "Firm two" 3 "Firm three (no trend)") rows(3) position(7) ring(0) size(small)) ///
       xtitle("Year") ytitle("Investment") ///
       graphregion(color(white)) plotregion(color(white)) saving(/tmp/t108.svg, replace)
quietly import delimited using /tmp/t108.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "Vertical line at 1945. Three firms.") > 0
display "subtitle: " r(N)
quietly count if strpos(v1, ">Firm one<") + strpos(v1, ">Firm two<") + strpos(v1, ">Firm three (no trend)<") > 0
display "legend texts: " r(N)
quietly count if strpos(v1, "invest1") + strpos(v1, "General Motors") > 0
display "variable names or labels in the legend: " r(N)
quietly count if strpos(v1, "<circle") > 0
display "circles (20 points and the key): " r(N)
quietly count if strpos(v1, "<polygon") > 0
display "diamonds and triangles (40 points and two keys): " r(N)
quietly count if strpos(v1, "<polyline") > 0
display "lines: " r(N)
quietly count if strpos(v1, "stroke-dasharray") > 0 & strpos(v1, "#9f9f9f") > 0
display "dashed gray reference lines: " r(N)
quietly count if strpos(v1, ">1600.0<") + strpos(v1, ">200.0<") > 0
display "ticks in the format asked for: " r(N)
quietly count if strpos(v1, "#55752f") > 0
display "lines in forest_green: " (r(N) > 0)

display "=== 2. other forms ==="
use /tmp/t108.dta, clear
twoway (scatter invest1 year, msymbol(Sh)) (line invest2 year, lwidth(thick) lpattern(dash)) ///
       (scatter invest3 year, msymbol(X) mcolor(cranberry) msize(large)), ///
       ylabel(0 500 1000 1500, nogrid) xlabel(#4) legend(label(2 "Second") position(5)) saving(/tmp/t108.svg, replace)
quietly import delimited using /tmp/t108.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "<rect") > 0 & strpos(v1, "fill=" + char(34) + "white" + char(34) + " stroke=") > 0
display "hollow squares (20 points and the key): " r(N)
quietly count if strpos(v1, "stroke-width=" + char(34) + "2.6" + char(34)) > 0
display "thick lines: " r(N)
quietly count if strpos(v1, "<path") > 0 & strpos(v1, "#c10534") > 0
display "crosses in cranberry (20 points and the key): " r(N)
quietly count if strpos(v1, ">General Motors<") + strpos(v1, ">Second<") + strpos(v1, ">invest3<") > 0
display "legend: a variable label, a text given, a name: " r(N)
quietly count if strpos(v1, ">0<") + strpos(v1, ">500<") + strpos(v1, ">1000<") + strpos(v1, ">1500<") > 0
display "the four y ticks listed: " r(N)
quietly count if strpos(v1, "#dddddd") > 0 & strpos(v1, "x1=" + char(34) + "70" + char(34)) > 0
display "horizontal grid lines with nogrid: " r(N)

display "=== 3. what is not drawn is named ==="
use /tmp/t108.dta, clear
twoway (line invest1 year, lcolor(navy) bogus(1)) (line invest2 year), text(100 1940 "hi") yscale(log) ///
       ylabel(0 "none" 1000 "a lot") legend(order(1 "A" - "note" 2 "B") nosuch) graphregion(color(white)) scheme(s1mono)
twoway (line invest1 year, msymbol(Q) lwidth(fat))
* nothing to say about these
twoway (line invest1 year) (line invest2 year), legend(off) xscale(range(1930 1960)) title("A title", size(small)) note("A note")
twoway line invest1 year, title("One series") subtitle("no parentheses") xline(1940 1950, lpattern(dot))
quietly import delimited using tea_graph.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
quietly count if strpos(v1, "stroke-dasharray") > 0
display "two dotted lines from one xline(): " r(N)
quietly count if strpos(v1, "no parentheses") > 0
display "subtitle of the form without parentheses: " r(N)

display "=== 4. saving(file, replace) ==="
capture confirm file "/tmp/t108.svg, replace"
display "a file named with the comma: " (_rc == 0)
capture erase /tmp/t108.svg
capture erase /tmp/t108.dta
