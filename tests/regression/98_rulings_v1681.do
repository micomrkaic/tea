* 98_rulings_v1681
* (1) stored results keep the double: r(), e(), _b[], _se[] with 17
*     digits inside tea, 16 when written into a macro (as Stata writes
*     them); they kept 10 until v1.6.80
* (2) return list, ereturn list
* (3) the panel commands, and predict after them, work in panel order
*     and leave the rows as they found them; `in' and _n are refused
*     when the rows are out of that order
* (4) outreg2, excel: NAME.txt and the XML spreadsheet
display "=== 1. precision ==="
sysuse grunfeld, clear
quietly summarize invest
gen double z1 = (invest - r(mean)) / r(sd)
egen double m = mean(invest)
egen double s = sd(invest)
gen double z2 = (invest - m) / s
count if abs(z1 - z2) > 1e-14
quietly summarize invest
* twelve digits printed: more than the ten there were, and no more than
* every platform's arithmetic agrees on
display %18.12g r(sd)
local sd = r(sd)
display "macro and result agree to 1e-13: " (abs(`sd' - r(sd)) < 1e-13 & abs(`r(sd)' - r(sd)) < 1e-13)
display "digits in the macro: " (strlen("`sd'") >= 15)
display "`r(N)' `r(min)'"
local t = 1/3
local h = 0.5
local n = -0.25
local big = 123456789
display "`t' `h' `n' `big' `=2/3'"
scalar sc = 1/3
display "$sc"
quietly regress invest value capital
display %18.12g _b[value] %18.12g _se[value] %18.12g e(rmse) %18.12g e(r2)
gen double xb1 = _b[_cons] + _b[value]*value + _b[capital]*capital
predict double xb2, xb
count if abs(xb1 - xb2) > 1e-10
display "`e(N)' `e(df_r)' `e(cmd)'"

display "=== 2. return list, ereturn list ==="
* Sixteen digits from v1.6.84 (%18.0g, as in a macro).  The numbers
* listed here are ones every platform computes to the last digit: whole
* numbers and their thirds, no linear algebra.  The sixteen digits of an
* estimate differ in the last place between the native build and the
* WebAssembly one, so ereturn list is run and not printed.
quietly gen double q = year - 1934
quietly summarize q
return list
quietly gen double q3 = q/3
quietly summarize q3 in 1/3
return list
quietly gen double bign = 123456789
quietly summarize bign in 1/1
display "[`r(mean)'] [" r(mean) "]"
return list
drop q q3 bign
quietly xtset firm year
quietly xtreg invest value capital, fe
capture ereturn list
display "ereturn list rc " _rc

display "=== 3. the rows stay where they were ==="
quietly xtreg invest value capital if year > 1940, fe
display "in order   " %14.10f _b[value] " " e(N_g)
predict double u_a if e(sample), u
sort invest
gen long pos = _n
quietly xtreg invest value capital if year > 1940, fe
display "out of it  " %14.10f _b[value] " " e(N_g)
count if pos != _n
count if e(sample)
count if e(sample) & year <= 1940
predict double u_b if e(sample), u
count if pos != _n
count if (u_a < .) != (u_b < .)
count if abs(u_a - u_b) > 1e-9 & u_a < .
xtsum invest
count if pos != _n
capture noisily xtreg invest value in 1/50, fe
display _rc
capture noisily xtreg invest value if _n <= 50, fe
display _rc
sort firm year
quietly xtreg invest value in 1/50, fe
display e(N)

display "=== 4. outreg2, excel ==="
sysuse grunfeld, clear
quietly xtset firm year
label var value "Market value"
gen byte post = year >= 1945
quietly xtreg invest value post#c.capital, fe
outreg2 using /tmp/t98or.xls, replace excel label ctitle("(1) FE, a <b> & c") addtext(Firm FE, Yes) addnote("Note one.")
quietly xtreg invest value capital
outreg2 using /tmp/t98or.xls, append excel label ctitle("(2) RE") addtext(Firm FE, No)
type /tmp/t98or.txt
type /tmp/t98or.xls
display ""
quietly regress invest value
outreg2 using /tmp/t98plain.xls, replace
confirm file /tmp/t98plain.xls
capture confirm file /tmp/t98plain.txt
display "no .txt without excel: " (_rc != 0)
outreg2 using /tmp/t98stem, replace excel
confirm file /tmp/t98stem.txt
confirm file /tmp/t98stem.xml
