* 96_replication_gaps
* What running a paper's do-files through tea turned up (v1.6.79).
*  (1) a line continuation inside a { } block
*  (2) rename takes abbreviated old names
*  (3) duplicates tag; duplicates and isid compare long strings whole
*  (4) label define ..., replace | modify | add; rc 110 without one
*  (5) ipolate, with by: and epolate
*  (6) graph export (SVG; any other format is an error)
*  (7) `: var label x' and the other extended macro functions in a line;
*      `r(name)' and `e(name)'
*  (8) list: noobs, clean, abbreviate(); %12.0g and %12.0fc cells
*  (9) xtset lasts through drop, sort, rename and order, and through
*      save / use; a .dta written by Stata brings its xtset
* (10) the panel commands work in panel order and leave the rows as
*      they found them
* (11) xtreg without fe, re or be is random effects
* (12) e(sample) follows the rows through sort and drop
* (13) xtsum; pwcorr with if, sig, obs, star()
* (14) outreg2: keep(), drop(), an unknown option is an error, layout
* (15) ssc/net install with options; use of a missing file names it
display "=== 9a. a file with Stata's own xtset characteristics ==="
use tests/fixtures/xt_chars_118.dta, clear
xtset
use tests/fixtures/xt_chars_114.dta, clear
xtset
display "`r(panelvar)' `r(timevar)'"
quietly cd /tmp

display "=== 1. /// in a block ==="
sysuse grunfeld, clear
foreach v in invest value {
    quietly summarize `v' ///
        if year > 1940   // a comment after the continuation
    display "`v' " r(N)
}
if 1 {
    display "a" ///
        " b"
}

display "=== 2. rename, abbreviated ==="
rename inv investment
rename (val cap) (v k)
describe
capture noisily rename nosuch x
display _rc
rename (investment v k) (invest value capital)

display "=== 3. duplicates tag, long keys ==="
clear
set obs 6
gen id = 1 + (_n>2) + (_n>3)
gen x = _n
duplicates tag id, generate(tg)
list id x tg, noobs
capture noisily duplicates tag id, gen(tg)
display _rc
capture noisily duplicates tag id
display _rc
gen str s = "a"
replace s = 200*"x" + "1" in 1
replace s = 200*"x" + "2" in 2
replace s = 200*"x" + "2" in 3
duplicates report s
capture noisily isid s
display _rc
drop in 3/6
isid s
display "isid rc " _rc

display "=== 4. label define options ==="
label define yn 0 "no" 1 "yes"
capture noisily label define yn 2 "maybe"
display _rc
label define yn 2 "maybe", add
label define yn 1 "YES", modify
label list yn
label define yn 5 "five", replace
label list yn

display "=== 5. ipolate ==="
clear
set obs 12
gen g = 1 + (_n>6)
gen x = _n - 6*(g-1)
gen y = .
replace y = 10 if x==2 & g==1
replace y = 40 if x==5 & g==1
replace y = 7  if x==3 & g==2
sort g x
by g: ipolate y x, gen(yi)
by g: ipolate y x, gen(ye) epolate
ipolate y x, generate(yall)
ipolate y x if g==1, g(y1) epolate
list, noobs
capture noisily ipolate y x, gen(yi)
display _rc
capture noisily ipolate y, gen(q)
display _rc
capture noisily ipolate y x
display _rc

display "=== 6. graph export ==="
quietly scatter y x, saving(/tmp/t96g.svg)
* A PNG is made by rsvg-convert or inkscape when one is installed
* (v1.6.99).  With neither, and in the browser, the graph is written as
* SVG under the same name and a warning says so (v1.6.100).  Either way
* rc is 0 and exactly one of the two files is there.
* (tests/png_export.sh looks at the files themselves.)
capture erase /tmp/t96a.png
capture erase /tmp/t96a.svg
capture graph export "/tmp/t96a.png", replace width(1400)
display "png: rc " _rc
capture confirm file /tmp/t96a.png
local havepng = (_rc == 0)
capture confirm file /tmp/t96a.svg
display "the png, or else the svg: " (`havepng' + (_rc == 0) == 1)
capture erase /tmp/t96a.png
capture erase /tmp/t96a.svg
graph export /tmp/t96b.svg, replace
capture noisily graph export /tmp/t96b.svg
display _rc
* other formats are an error
capture noisily graph export /tmp/t96c.pdf, replace
display _rc
capture noisily graph export /tmp/t96c.svg, as(pdf) replace
display _rc
capture noisily graph export /tmp/t96c.png, width(wide) replace
display _rc
* a Stata color that SVG does not know is a color now (the line was not
* drawn, without a word); any other unknown name is a warning (v1.6.99)
twoway (line y x, lcolor(forest_green)) (line y x, lcolor(gs10)), saving(/tmp/t96g.svg, replace)
twoway (line y x, lcolor(no_such_color)), saving(/tmp/t96g.svg, replace)

display "=== 7. extended macro functions in a line; stored results ==="
sysuse grunfeld, clear
label var invest "Gross investment"
display "`: var label invest' / `: variable label val'"
label define fl 0 "Domestic" 1 "Foreign"
gen foreign = firm > 5
label values foreign fl
display "`: value label foreign' / `: label fl 1' / `: label (foreign) 0' / `: label fl 7'"
display "`: type invest' `: format invest'"
sort foreign firm year
display "`: sortedby'"
local lst a b "c d" e
display `: word count `lst'' " [`: word 3 of `lst'']"
global G : word 2 of `lst'
local L : length local lst
display "$G `L' [`: display %6.2f 3.14159']"
foreach v of varlist invest value {
    label var `v' "L5.`: var label `v''"
}
describe invest value
capture noisily display "`: var label nosuch'"
display _rc
capture noisily display "`: nonsense thing'"
display _rc
capture noisily global z : subinstr local lst "a" "b"
display _rc
quietly summarize invest
display "`r(N)' `r(min)' [`r(nosuch)']"
quietly regress invest value
display "`e(cmd)' `e(depvar)' `e(N)' `e(df_r)'"

display "=== 8. list options and formats ==="
list firm year invest in 1/2, noobs
list firm year invest in 1/2, sep(0) noobs abbrev(12) clean
list firm year in 1/2, clean noheader
clear
set obs 2
gen a = 2000 + _n/3
gen b = 1234567
format a %12.0g
format b %12.0fc
list

display "=== 9b. xtset lasts ==="
sysuse grunfeld, clear
quietly xtset firm year
quietly xtreg invest value capital, fe
display "ref        " %12.8f _b[value] " " e(N_g)
gen z = 1
drop z
quietly xtreg invest value capital, fe
display "after drop " %12.8f _b[value] " " e(N_g)
sort invest
xtreg invest value capital, fe
display "after sort " %12.8f _b[value] " " e(N_g)
rename firm id
rename year yr
order yr id
xtset
sort invest
quietly xtreg invest value capital, fe
display "renamed    " %12.8f _b[value] " " e(N_g)
save /tmp/t96xt.dta, replace
clear
use /tmp/t96xt.dta
xtset
drop yr
capture noisily xtset
display _rc
sysuse grunfeld, clear
capture noisily xtreg invest value, fe
display _rc

display "=== 11. xtreg default ==="
quietly xtset firm year
quietly xtreg invest value capital
display %12.8f _b[value]
quietly xtreg invest value capital, re
display %12.8f _b[value]
capture noisily xtreg invest value capital, fe re
display _rc

display "=== 12. e(sample) follows the rows ==="
quietly regress invest value capital if year>1940
count if e(sample) & year<=1940
sort invest
count if e(sample) & year<=1940
drop if firm==1
count if e(sample)
gsort -invest
count if e(sample) & year<=1940
quietly xtreg invest value if year>1945, fe
sort value
predict u if e(sample), u
count if u<. & year<=1945
sysuse grunfeld, clear
count if e(sample)

display "=== 13. xtsum, pwcorr ==="
quietly xtset firm year
drop if firm==3 & year>1940
drop if firm==7 & year<1950
xtsum invest value
display %10.6f r(sd_b) " " %10.6f r(sd_w) " " r(Tbar) " " r(n)
sort invest
xtsum invest if year>1937
sysuse grunfeld, clear
replace capital = . if firm==2
pwcorr invest value capital if year>1940, sig star(.05) obs
display %8.6f r(rho) " " r(N)
capture noisily pwcorr invest value, bonferroni
display _rc

display "=== 14. outreg2 ==="
sysuse grunfeld, clear
quietly xtset firm year
gen post = year>=1945
label var value "Market value"
quietly xtreg invest value c.capital##i.post, fe vce(cluster firm)
outreg2 using /tmp/t96or.txt, replace label ctitle("(1) FE, clustered") ///
    keep(value 1.post 1.post#c.capital) addstat("Within R2", e(r2_w), "N", e(N)) ///
    addtext(Firm FE, Yes) addnote("A note.")
quietly xtreg invest value capital
outreg2 using /tmp/t96or.txt, append label ctitle("(2) RE") drop(capital) addtext(Firm FE, No)
quietly regress invest value capital i.post
outreg2 using /tmp/t96or.txt, append label ctitle("(3) OLS") nocons
type /tmp/t96or.txt
capture noisily outreg2 using /tmp/t96or.txt, append tex
display _rc
capture noisily outreg2 using /tmp/t96or.txt, append keep(valeu)
display _rc
capture noisily outreg2 using /tmp/t96or.txt, append keep(value) drop(capital)
display _rc

display "=== 15. ssc, net, use ==="
ssc install estout, replace
net install xtscc, from(http://example.org) replace
capture noisily use /tmp/t96_nosuch.dta, clear
display _rc

display "=== 16. xtreg with more than 64 regressors and robust errors ==="
* (the Wald F kept its list of regressors in 64 slots on the stack)
sysuse grunfeld, clear
quietly xtset firm year
forvalues j = 1/70 {
    quietly gen w`j' = sin(_n * `j') + cos(year * `j' / 7)
}
quietly xtreg invest value capital w1-w70, fe vce(robust)
display %10.6f _b[value] " " %10.6f _b[w70] " " e(N) " " e(N_g)
