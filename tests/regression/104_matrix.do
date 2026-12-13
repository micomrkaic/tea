* 104_matrix
* v1.6.92:
*  (1) matrix: a copy of a stored matrix under a name, a literal, list,
*      dir, drop; NAME[i,j], rowsof(), colsof() in an expression.  No
*      matrix expressions: tea reads what a command stored.
*  (2) vargranger leaves r(gstats)
*  (3) \` and \$ are the character itself: no macro is looked up
display "=== 1. e(b), e(V) ==="
sysuse grunfeld, clear
quietly regress invest value capital
matrix b = e(b)
matrix V = e(V)
matrix list b
matrix list V
matrix list e(b)
display rowsof(b) " " colsof(b) " " rowsof(V) " " colsof(V)
display %10.6f b[1,1] " " %10.6f _b[value] "   " %12.8f V[2,2] " " %12.8f _se[capital]^2
local k = colsof(b)
forvalues j = 1/`k' {
    display "coefficient `j': " %10.5f b[1,`j']
}
scalar s = 2*b[1,2]
display %10.6f s
generate double fit = b[1,1]*value + b[1,2]*capital + b[1,3]
quietly summarize fit
display "mean of the fit " %10.4f r(mean)
* the copy stays when the estimation is replaced
quietly regress invest value
display "after another regress: " colsof(b) " " %10.6f b[1,1]
matrix b2 = e(b)
display colsof(b2)

display "=== 2. a literal, a copy, dir, drop ==="
matrix A = (1, 2 \ 3, 4 \ 5, .)
matrix list A
display A[2,1] " " A[3,2] " " rowsof(A) " " colsof(A)
matrix define C = A
display C[3,1]
matrix A = (7)
display A[1,1] " " C[1,1]
matrix dir
matrix drop A
capture noisily matrix list A
display "rc = " _rc
matrix drop _all
matrix dir
display "variables are subscripted as before: " invest[3] " " value[_N]

display "=== 3. what is refused ==="
quietly regress invest value capital
matrix b = e(b)
capture noisily display b[1,4]
display "rc = " _rc
capture noisily display b[0,1]
display "rc = " _rc
capture noisily display b[1,x]
display "rc = " _rc
capture noisily matrix D = b + b
display "rc = " _rc
capture noisily matrix D = (1, 2 \ 3)
display "rc = " _rc
capture noisily matrix D = (1, a)
display "rc = " _rc
capture noisily matrix D = nosuch
display "rc = " _rc
capture noisily matrix D = r(nosuch)
display "rc = " _rc
capture noisily display rowsof(nosuch)
display "rc = " _rc
capture noisily matrix drop nosuch
display "rc = " _rc
capture noisily matrix
display "rc = " _rc

display "=== 4. vargranger: r(gstats) ==="
keep if firm <= 2
keep firm year invest
quietly reshape wide invest, i(year) j(firm)
quietly tsset year
quietly var invest1 invest2, lags(1/2)
quietly vargranger
matrix g = r(gstats)
display rowsof(g) " " colsof(g)
display %9.4f g[1,1] " " g[1,2] " " %9.4f g[1,3]
display %9.4f g[3,1] " " g[4,2] " " %9.4f g[4,3]
* a new set of r() results takes the matrix with it
quietly summarize invest1
capture noisily matrix g2 = r(gstats)
display "rc = " _rc
display "the copy stays: " rowsof(g)

display "=== 5. the backslash before a macro character ==="
local v abc
global gg xyz
display "expanded: `v' $gg"
display "not expanded: \`v' \$gg"
tempname h
file open `h' using /tmp/tea_reg104_sub.do, write replace text
file write `h' "local v inner" _n
file write `h' "display " `"""' "in the written do-file: \`v'" `"""' _n
file close `h'
type /tmp/tea_reg104_sub.do
do /tmp/tea_reg104_sub.do
capture erase /tmp/tea_reg104_sub.do
