* probe_graphbar.do -- run in Stata only, from the comparison folder:
*
*     stata-se -b do /path/to/tea/tools/compare/probe_graphbar.do
*     grep '^PROBE' probe_graphbar.log
*
* Question: with two over() groups,  graph bar (percent), over(a) over(b)
* draws percentages of what -- of all observations, of the outer group
* (b), or of the inner group (a)?  Nothing is left in r(), so the graph
* is exported as SVG and the rectangles of the file are printed; their
* heights are compared with the three candidates printed first.
* A Stata log starts with the licence: paste the PROBE lines only.
version 14
set more off
use grunfeld, clear
generate byte big = invest > 100
* 50 late rows and 150 early ones: the three candidates then differ in
* the ratios of the bars, not only in their scale
generate byte late = year >= 1950
* the candidates: for each cell, its share of all, of its late group
* (the outer one), and of its big group (the inner one)
quietly count
local N = r(N)
forvalues l = 0/1 {
    forvalues b = 0/1 {
        quietly count if big == `b' & late == `l'
        local n = r(N)
        quietly count if late == `l'
        local nl = r(N)
        quietly count if big == `b'
        local nb = r(N)
        display "PROBE cell late=`l' big=`b' n=`n'  of_all=" %6.2f 100*`n'/`N' "  of_outer=" %6.2f 100*`n'/`nl' "  of_inner=" %6.2f 100*`n'/`nb'
    }
}
foreach what in percent count {
    capture noisily graph bar (`what'), over(big) over(late) nodraw
    display "PROBE `what' graph.rc " _rc
    capture noisily graph export probe_bar_`what'.svg, replace
    display "PROBE `what' export.rc " _rc
    if _rc {
        * a graph made with nodraw may not be there to export: draw it
        capture noisily graph bar (`what'), over(big) over(late)
        capture noisily graph export probe_bar_`what'.svg, replace
        display "PROBE `what' export.drawn.rc " _rc
    }
    capture confirm file probe_bar_`what'.svg
    if _rc == 0 {
        preserve
        quietly import delimited using probe_bar_`what'.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
        quietly keep if strpos(v1, "<rect") > 0
        local nr = _N
        display "PROBE `what' rects `nr'"
        forvalues i = 1/`nr' {
            local line = substr(v1[`i'], 1, 200)
            display `"PROBE `what' rect `i' `line'"'
        }
        restore
    }
}
* the same question for the labels of the y axis: the text of the file
capture confirm file probe_bar_percent.svg
if _rc == 0 {
    preserve
    quietly import delimited using probe_bar_percent.svg, delimiter(tab) varnames(nonames) stringcols(_all) clear
    quietly keep if strpos(v1, "<text") > 0
    local nr = _N
    forvalues i = 1/`nr' {
        local line = substr(v1[`i'], 1, 200)
        display `"PROBE percent text `i' `line'"'
    }
    restore
}
display "PROBE done"
