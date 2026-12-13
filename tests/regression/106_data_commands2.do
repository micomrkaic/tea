* 106_data_commands2
* v1.6.95: expand, fillin, tsfill, xtile, split.  And three faults found
* on the way:
*  - rows added after a sort were written past the end of a column's
*    memory (sort, then set obs / append / input)
*  - tsset panelvar timevar took the first name for the time variable
*    and dropped the second
*  - lpirf with no lags() took the lags 1 to 4; Stata takes 1 and 2
display "=== 1. expand ==="
clear
input str5 name n w
"a" 2 1.5
"b" 0 2
"c" 3 .
"d" -1 4
"e" . 5
"f" 2.6 6
end
expand n, generate(dup)
list, noobs
expand 2 if name == "b"
display _N
expand =1.4 in 1
display _N
expand = n - 1 in 3
display _N
capture noisily expand
display "rc = " _rc
capture noisily expand 2, generate(dup)
display "rc = " _rc
capture noisily expand name
display "rc = " _rc
capture noisily expand 2 if nosuch > 1
display "rc = " _rc

display "=== 2. fillin ==="
clear
input id year x str3 g
1 2000 10 "p"
1 2002 12 "q"
2 2001 21 "p"
3 2000 30 "q"
end
fillin id year
list, noobs
capture noisily fillin id year
display "rc = " _rc
drop _fillin
keep if x < .
fillin g id
list g id x _fillin, noobs
capture noisily fillin
display "rc = " _rc
capture noisily fillin nosuch
display "rc = " _rc
drop _fillin
capture noisily fillin id if x > 1
display "rc = " _rc

display "=== 3. tsfill, and tsset with two names ==="
keep if x < .
tsset id year
tsset
tsfill
list id year x, noobs
tsfill, full
list id year x, noobs
* the lag operator sees the new rows
generate lx = L.x
list id year x lx if id == 1, noobs
clear
input t y
1 5
2 6
5 9
7 11
end
capture noisily tsfill
display "rc = " _rc
tsset t
tsfill
list, noobs
tsfill
capture noisily tsfill, full
display "rc = " _rc
capture noisily tsfill y
display "rc = " _rc
replace t = 2 in 1
capture noisily tsfill
display "rc = " _rc

display "=== 4. xtile ==="
clear
input x w
1 1
2 1
3 2
4 1
5 1
6 3
7 1
8 1
9 1
. 1
end
xtile q2 = x
xtile q4 = x, nquantiles(4)
xtile q3 = x, nq(3)
xtile qw = x [fweight=w], nq(4)
xtile qi = x if x > 2, nq(2)
generate cp = 3 in 1
replace cp = 6 in 2
xtile qc = x, cutpoints(cp)
xtile double qe = x*x, nq(3)
list x w q2 q4 q3 qw qi qc qe, noobs
* the cut points are those of summarize, detail
quietly summarize x, detail
display r(p25) " " r(p50) " " r(p75)
capture noisily xtile q2 = x
display "rc = " _rc
capture noisily xtile zz = x, altdef
display "rc = " _rc
capture noisily xtile zz = x, nq(1)
display "rc = " _rc
capture noisily xtile zz = x, nq(4) cutpoints(cp)
display "rc = " _rc
capture noisily xtile zz
display "rc = " _rc
capture noisily xtile zz = x [iweight=w]
display "rc = " _rc

display "=== 5. split ==="
clear
input k str20 s
1 "a b c"
2 "  d  e "
3 "f,g,,h"
4 ""
5 "10 20 30"
6 "1,2,x"
7 "solo"
8 "p, q"
9 "u;v,w"
end
split s
display r(nvars) " [`r(varlist)']"
list s s1 s2 s3, noobs
split s, parse(,) generate(c)
list s c1 c2 c3 c4, noobs
split s, parse(, ";") generate(m) limit(2)
list s m1 m2, noobs
split s if k == 5, generate(n) destring
describe n1 n2 n3
list k n1 n2 n3 if k >= 4 & k <= 6, noobs
split s if k == 6, parse(",") generate(kk) destring
describe kk1 kk2 kk3
split s if k == 6, parse(",") generate(kf) destring force
list k kf1 kf2 kf3 if k == 6, noobs
* at blanks a run of them is one break; notrim does not go with that
capture noisily split s in 2, notrim generate(t)
display "rc = " _rc
split s in 2, notrim parse(,) generate(t)
display r(nvars) " [" t1[2] "]"
* parse(" ") is not the default: an empty part between two blanks
split s in 2, parse(" ") generate(pb)
display r(nvars) " [" pb1[2] "|" pb2[2] "|" pb3[2] "]"
capture noisily split k
display "rc = " _rc
capture noisily split s, generate(c)
display "rc = " _rc
capture noisily split s, force
display "rc = " _rc
capture noisily split s, limit(0)
display "rc = " _rc
capture noisily split s k
display "rc = " _rc
split s if k == 4, generate(e)
display r(nvars) " [`r(varlist)']"
* a parse string at the very end has no part after it
replace s = "t,u," in 7
split s in 7, parse(,) generate(tr)
display r(nvars) " [" tr1[7] "|" tr2[7] "]"

display "=== 6. rows added after a sort ==="
sysuse grunfeld, clear
sort invest
set obs 230
display _N " " invest[1] " " missing(invest[230])
sysuse grunfeld, clear
gsort -invest
expand 2 in 1/40
display _N " " invest[1] " " invest[201]
sysuse grunfeld, clear
xtset firm year
tsfill, full
display _N

display "=== 7. lpirf: the lags 1 and 2 unless lags() says otherwise ==="
sysuse grunfeld, clear
keep if firm == 1
quietly tsset year
quietly lpirf invest
matrix b = e(b)
display colsof(b) " " e(lags) " " e(N) " " %8.5f b[1,1]
