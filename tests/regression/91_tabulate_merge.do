* 91_tabulate_merge — tabulate with two variables, merge's checks and
* update, reshape's column order (v1.6.68).
sysuse grunfeld, clear
gen byte era = 1 + (year >= 1942) + (year >= 1949)
replace era = . if firm == 10 & year > 1950
gen byte big = value > 1000
label define eral 1 "early" 2 "war" 3 "late"
label values era eral
* one variable: numeric order, cumulative percent, r()
tabulate firm if year < 1937
display "r(N) = " r(N) "  r(r) = " r(r)
tabulate era
tabulate era, missing nolabel
display "r(N) = " r(N) "  r(r) = " r(r)
tabulate era, sort
* two variables
tabulate era big
display "r(N) = " r(N) "  r(r) = " r(r) "  r(c) = " r(c)
tabulate era big, chi2 lrchi2 V
display "chi2 = " %8.4f r(chi2) "  p = " %6.4f r(p) "  lr = " %8.4f r(chi2_lr) "  V = " %6.4f r(CramersV)
tabulate big era, row column cell nofreq
tabulate era big [fweight = firm], chi2
display "weighted N = " r(N)
tabulate era big if firm <= 2, missing
* indicator variables
quietly tabulate era, generate(e_)
quietly summarize e_2
display "e_2: n = " r(N) "  sum = " r(sum)
* what tabulate refuses
capture noisily tabulate firm year big
display "three variables: rc = " _rc
capture noisily tabulate era, chi2
display "chi2 with one variable: rc = " _rc
capture noisily tabulate era, generate(e_)
display "generate() onto existing names: rc = " _rc
tab1 big era
quietly describe
display "describe: r(N) = " r(N) "  r(k) = " r(k) "  c(N) = " c(N) "  c(k) = " c(k)

* ---- merge ----
sysuse grunfeld, clear
collapse (mean) mval = value, by(firm)
drop if firm == 4
set obs 10
replace firm = 77 in 10
replace mval = 1 in 10
tempfile firms
quietly save `firms'
sysuse grunfeld, clear
drop if firm == 9
merge m:1 firm using `firms'
tabulate _merge
* _merge is in the way of a second merge
capture noisily merge m:1 firm using `firms'
display "second merge: rc = " _rc
* 1: means unique
sysuse grunfeld, clear
capture noisily merge 1:1 firm using `firms'
display "1:1 on a key that repeats: rc = " _rc "  _N = " _N
* assert() stops the do-file's logic with rc 9 and leaves _merge to look at
capture noisily merge m:1 firm using `firms', assert(match)
display "assert(match): rc = " _rc
quietly count if _merge == 1
display "rows only in master: " r(N)
sysuse grunfeld, clear
quietly merge m:1 firm using `firms', keep(match using) nogenerate
display "keep(match using): _N = " _N
sysuse grunfeld, clear
capture noisily merge m:1 firm using `firms', keep(matched_only)
display "bad keep(): rc = " _rc
capture noisily merge m:1 firm using `firms', keepusing(nosuch)
display "bad keepusing(): rc = " _rc
* update: 4 where a missing value was filled, 5 where the two disagree
sysuse grunfeld, clear
quietly keep if year == 1935
keep firm invest value capital
tempfile full
quietly save `full'
quietly replace value = . if firm <= 3
quietly replace invest = 0 if firm == 5
merge 1:1 firm using `full', update
tabulate _merge
quietly summarize invest
display "update keeps the master's value in a conflict: sum(invest) = " %9.2f r(sum)
drop _merge
quietly merge 1:1 firm using `full', update replace
quietly summarize invest
display "update replace takes the using value: sum(invest) = " %9.2f r(sum)

* ---- reshape ----
sysuse grunfeld, clear
quietly keep if year <= 1937
reshape wide invest value capital, i(firm) j(year)
describe
reshape long invest value capital, i(firm) j(year)
display "back to long: _N = " _N "  first rows " firm[1] " " year[1] ", " firm[4] " " year[4]
