* 99_stata_run12
* What the twelfth Stata run showed (v1.6.82).
*  (1) display with no format follows Stata's %10.0g; a number in a
*      macro follows %18.0g.  The values in sections 1a and 1b are the
*      ones Stata printed in run 12, and those of 1c, but for its third
*      line, the ones it printed in run 13 (v1.6.83: a whole number has
*      no rule of its own; plain notation goes down to 1e-5).
*  (2) in and _n in a panel command count the rows on screen, also when
*      the rows are not in panel order
display "=== 1a. display, as Stata printed ==="
display "[" 1/3 "] [" 2/3 "] [" -0.5 "] [" 1/3000 "]"
display "[" 1e-5/3 "] [" 1e-12/3 "] [" 1000/3 "] [" 1234567.891 "]"
display "[" 123456789.5 "] [" 1e10/3 "] [" 1e15/3 "] [" 12345678 "] [" 123456789012 "]"
display "=== 1b. macros, as Stata printed ==="
local a = 1/3
local b = 2/3
local c = 0.5
local d = -0.25
local e = 1234567.891
local f = 0.1 + 0.2
local g = 1e-5 / 3
local h = 123456789012
display "[`a'] [`b'] [`c'] [`d']"
display "[`e'] [`f'] [`g'] [`h'] [`=2/3']"
display "=== 1c. the edges ==="
display "[" 123456789 "] [" 2^30 "] [" 1e8 "] [" 1e10 "] [" 1/30000 "]"
display "[" -1/3 "] [" 99999999.99 "] [" 9.99999999 "] [" 1e-100/3 "] [" -1e-5/3 "]"
display "[" 0 "] [" 5 "] [" -17.25 "] [" 1/7 "] [" 22/7 "] [" 1e5/7 "]"
display "[" %9.0g 1/3 "] [" %12.0g 1/3 "] [" %12.0g 123456789.5 "] [" %8.0g 12345.678 "]"
local i = 1/30000
local j = 1e17/3
local k = 12345678901234567
local l = -1e-100/3
display "[`i'] [`j'] [`k'] [`l']"
scalar s = 1/3
scalar list
clear
set obs 3
gen x = _n / 3000
format x %10.0g
list, noobs

display "=== 2. in and _n when the rows are not in panel order ==="
sysuse grunfeld, clear
quietly xtset firm year
sort invest
gen long pos = _n
gen byte pick = _n <= 120
quietly xtreg invest value capital if pick, fe
display "marker " %14.10f _b[value] " " e(N) " " e(N_g)
quietly xtreg invest value capital in 1/120, fe
display "in     " %14.10f _b[value] " " e(N) " " e(N_g)
quietly xtreg invest value capital if _n <= 120, fe
display "_n     " %14.10f _b[value] " " e(N) " " e(N_g)
quietly xtreg invest value capital if year > 1936 in 1/120, fe
display "if+in  " %14.10f _b[value] " " e(N)
quietly xtreg invest value capital if year > 1936 & pick, fe
display "if&pick" %14.10f _b[value] " " e(N)
count if pos != _n
count if e(sample)
xtsum invest in 1/120
describe
