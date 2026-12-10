* 82_qualifier_guard — no command may ignore if, in, a weight or by:.
* Each line below used to run on the whole dataset as if the qualifier
* were not there.  Now the command either honours it or refuses (101;
* 190 for by:).
sysuse grunfeld, clear
gen w = 1 + mod(_n,3)
gen hi = invest > 100
* --- refused: whole-dataset commands ---
capture noisily describe if firm == 1
display "describe if      rc=" _rc
capture noisily sort invest in 1/5
display "sort in          rc=" _rc
capture noisily save /tmp/tea_reg82.dta if firm == 1, replace
display "save if          rc=" _rc
capture noisily codebook invest if firm == 1
display "codebook if      rc=" _rc
* --- refused: weights where they mean nothing or are not implemented ---
capture noisily generate z = invest [aweight=w]
display "generate weight  rc=" _rc
capture noisily list invest in 1/2 [fweight=w]
display "list weight      rc=" _rc
capture noisily tabstat invest [aweight=w]
display "tabstat weight   rc=" _rc
capture noisily collapse (mean) invest [pweight=w]
display "collapse pweight rc=" _rc
* --- a subscript is not a weight ---
generate first = invest[_n==1]
display "invest[_n==1] in row 1 = " first[1] ", row 2 = " first[2]
* --- honoured: tabulate in, recode if, egen if ---
tabulate hi in 1/20
recode hi (1 = 5) if firm == 1
count if hi == 5
egen m1 = mean(invest) if firm == 1
count if m1 < .
* --- by: refused where the command does not work by group ---
sort firm year
capture noisily by firm: count
display "by: count        rc=" _rc
capture noisily by firm: list invest in 1/2
display "by: list         rc=" _rc
capture noisily by firm: display "x"
display "by: display      rc=" _rc
capture noisily by firm: egen g = group(year)
display "by: egen group() rc=" _rc
capture noisily by firm: keep in 1/3
display "by: keep in      rc=" _rc
* --- by: on unsorted data stops the do-file (it used to carry on) ---
sort invest
capture noisily by firm: generate k = _n
display "by: unsorted     rc=" _rc
