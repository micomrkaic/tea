* make_data.do — run this in TEA, in the folder where the comparison will
* run.  It writes the datasets compare.do reads, so that tea and Stata
* work on the same numbers:
*
*     tea tools/compare/make_data.do
*
* Output: grunfeld.dta airline.dta nile.dta longley.dta nmes1988.dta
sysuse grunfeld, clear
save grunfeld.dta, replace
sysuse airline, clear
save airline.dta, replace
sysuse nile, clear
save nile.dta, replace
sysuse longley, clear
save longley.dta, replace
sysuse nmes1988, clear
save nmes1988.dta, replace
