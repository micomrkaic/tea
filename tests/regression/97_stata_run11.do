* 97_stata_run11
* What the eleventh Stata run and the paper's own table showed (v1.6.80).
*  (1) a star comment with the continuation mark on it takes the next
*      line; a continued line that begins with a star is a product
*  (2) xtreg: a regressor the within regression omits takes no degree
*      of freedom (fe: se, sigma_e, F as without it; re: sigma_e, and
*      with it every coefficient)
*  (3) display: .5 under %g.  (A format of the wrong kind: Stata sets
*      it aside; tea did in v1.6.80 and stops again from v1.6.81.)
*  (4) tabstat: the count of a variable with no observations is 0
*  (5) outreg2: the base level of an interaction is marked 0b.
display "=== 1. comments ==="
local a 0
* a comment that runs on ///
local a 1
display "star comment, mark at the end: `a'"
local b 0
* the mark in the middle /// of a comment
local b 1
display "star comment, mark in the middle: `b'"
local d 0
// a double-slash comment with the mark ///
local d 1
display "double-slash comment: `d'"
foreach v in x y {
    * in a block ///
    display "never shown"
    display "block `v'"
}
sysuse grunfeld, clear
gen y6 = 2 ///
    * 3
display y6[1]

display "=== 2. a regressor that does not vary within panels ==="
quietly xtset firm year
gen byte big = firm <= 3
quietly xtreg invest value capital, fe
display %12.8f _se[value] " " %12.8f e(sigma_e) " " e(df_r) " " %10.5f e(F)
quietly xtreg invest value capital big, fe
display %12.8f _se[value] " " %12.8f e(sigma_e) " " e(df_r) " " %10.5f e(F)
quietly drop if firm == 3 & year > 1940
quietly drop if firm == 7 & year < 1950
quietly drop if firm == 9 & year != 1944
xtreg invest value capital big, re
display %12.8f _b[value] " " %12.8f _b[big] " " %12.8f e(sigma_u) " " %12.8f e(sigma_e)

display "=== 3. display formats ==="
capture noisily display "[" %9.2f "abc" "]"
display _rc
capture noisily display "[" %9s 5 "]"
display _rc
display "[" %9.0g .5 "] [" %9.0g -.5 "] [" %9.2f .5 "]"
display "[" %21.15g .931021530849239 "]"

display "=== 4. tabstat with no observations ==="
gen empty = .
tabstat invest empty, statistics(n mean sum)

display "=== 5. outreg2: the base level of an interaction ==="
sysuse grunfeld, clear
quietly xtset firm year
gen byte post = year >= 1945
quietly xtreg invest value post#c.capital, fe
outreg2 using /tmp/t97or.txt, replace keep(value 0b.post#c.capital 1.post#c.capital)
quietly xtreg invest value post#c.capital, fe
outreg2 using /tmp/t97or.txt, append keep(value 0.post#c.capital)
type /tmp/t97or.txt
