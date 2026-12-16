* probe_graphbar.do -- run in Stata only, from the comparison folder:
*
*     stata-se -b do /path/to/tea/tools/compare/probe_graphbar.do
*     grep '^PROBE' probe_graphbar.log
*
* Question: with two over() groups,  graph bar (percent), over(a) over(b)
* draws percentages of what -- of all observations, of the outer group
* (b), or of the inner group (a)?  Nothing is left in r(), so the graph
* is exported as SVG and the file is read back: the first pieces of it
* that draw a rectangle, a path or a text are printed, with the three
* candidates before them.
* A Stata log starts with the licence: paste the PROBE lines only.
*
* (The first version of this probe read the file with import delimited
* and found no line of it that began with a rectangle.  This one reads
* the file whole, with fileread(), and looks for the pieces in it.)
version 14
set more off
use grunfeld, clear
generate byte big = invest > 100
* 50 late rows and 150 early ones: the three candidates then differ in
* the ratios of the bars, not only in their scale
generate byte late = year >= 1950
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
    capture noisily graph bar (`what'), over(big) over(late)
    display "PROBE `what' graph.rc " _rc
    capture erase probe_bar_`what'.svg
    capture noisily graph export probe_bar_`what'.svg, replace
    display "PROBE `what' export.rc " _rc
    scalar zzs = fileread("probe_bar_`what'.svg")
    display "PROBE `what' length " strlen(zzs)
    display "PROBE `what' head " subinstr(subinstr(substr(subinstr(subinstr(zzs, char(10), " ", .), char(13), " ", .), 1, 300), "{", "(", .), "}", ")", .)
    foreach tag in rect path text {
        scalar zzr = zzs
        local shown 0
        scalar zzpos = strpos(zzr, "<`tag'")
        while zzpos > 0 & `shown' < 24 {
            scalar zzpiece = substr(zzr, zzpos, 230)
            scalar zzpiece = subinstr(subinstr(subinstr(zzpiece, char(10), " ", .), char(13), " ", .), char(9), " ", .)
            * display reads braces as markup: show them as parentheses
            scalar zzpiece = subinstr(subinstr(zzpiece, "{", "(", .), "}", ")", .)
            local ++shown
            display "PROBE `what' `tag' `shown' " zzpiece
            scalar zzr = substr(zzr, zzpos + 5, .)
            scalar zzpos = strpos(zzr, "<`tag'")
        }
        display "PROBE `what' `tag' shown `shown'"
    }
}
display "PROBE done"
