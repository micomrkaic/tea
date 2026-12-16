* 115_run29
* v1.6.106: what run 29 of the comparison and the project of v1.6.105
* showed beside the state-space work.
sysuse nile, clear
tsset year
display "=== 1. e() after a do-file: what its estimation command left ==="
* (the log likelihood, e(N) and e(rank) of arima and sspace were gone
* once the do-file returned)
do tests/fixtures/est_sub.do
display %9.3f e(ll) " " e(N) " " %7.4f _b[ar1]
estat ic
display "=== 2. a statement over several lines under #delimit ; ==="
* (an option on a line of its own, after a tab, was not seen)
#delimit ;
summarize flow
	if year > 1900,
	detail ;
#delimit cr
display r(N) " " r(p50)
display "=== 3. fileread(), fileexists() ==="
file open fh using /tmp/tea_t115.txt, write text replace
file write fh "first line" _n "second <rect x=1> line" _n
file close fh
scalar s = fileread("/tmp/tea_t115.txt")
display strlen(s) " " strpos(s, "<rect") " [" substr(s, 1, 10) "]"
display fileexists("/tmp/tea_t115.txt") " " fileexists("/tmp/tea_no_such_file.txt")
display fileread("/tmp/tea_no_such_file.txt")
erase /tmp/tea_t115.txt
display "=== 4. constraints: scalars, products, signs, what is refused ==="
scalar k = 2
scalar half = .5
constraint drop _all
constraint 1 [lev]L.lev = half*k
constraint 2 [flow]lev = 1
constraint 3 [flow]e.flow = -(-3)*[lev]e.lev
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1/3)
matrix b = e(b)
display b[1,1] " " b[1,3] " " %6.3f b[1,4]/b[1,2] " " e(rank)
constraint 3 3*[lev]e.lev - [flow]e.flow = 0
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1/3)
matrix b = e(b)
display %6.3f b[1,4]/b[1,2]
constraint 3 [flow]e.flow = 1.5e+1*[lev]e.lev/5
quietly sspace (lev L.lev e.lev, state noconstant) (flow lev e.flow, noconstant), constraints(1/3)
matrix b = e(b)
display %6.3f b[1,4]/b[1,2]
sysuse grunfeld, clear
display "=== 5. graphs: what Stata takes, tea takes ==="
keep if firm == 1
tsset year
capture noisily twoway (bar invest year [aweight=capital]) (area value year [aweight=capital])
display _rc
capture noisily tsline invest [aweight=capital]
display _rc
generate wneg = cond(year == 1940, -1, 1)
capture noisily twoway (lfit invest value [aweight=wneg])
display _rc
capture noisily kdensity D.invest, nograph
display _rc
capture noisily twoway (kdensity D.invest)
display _rc
capture noisily twoway (histogram D.invest)
display _rc
generate lo = invest - 1
generate hi = invest + 1
capture noisily twoway (rcap lo hi year [aweight=capital])
display _rc
* the bins as data: no row for an empty bin
sysuse grunfeld, clear
twoway__histogram_gen invest, bin(8) frequency gen(h x)
list h x in 1/7
