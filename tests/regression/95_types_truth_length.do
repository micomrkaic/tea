* 95_types_truth_length — three things tea did without saying so
* (1) A string where a number is needed, or the other way round, was read
*     as missing: `keep if code > 0' kept every row, `gen z = name * 2'
*     was all missing.  Stata: type mismatch, r(109).  Checked when the
*     expression is parsed, so nothing is touched.
* (2) A missing value as a condition counted as false.  In Stata true is
*     "not 0", and missing is not 0: `keep if x' keeps missing x,
*     . & 1 is 1, !. is 0, cond(., a, b) is a.
* (3) Text was cut to fit: a macro at 2,047 characters, a string literal
*     at 255, a command at 4,095 (2,047 for each part).  Macros and
*     literals have no limit now; a command that does not fit is an error.
clear
set obs 2
gen s = "ab"
gen x = _n
foreach e in "s - 1" "s + x" "s / 2" "-s" "!s" "s & 1" "s > 0" "strlen(x)" "sqrt(s)" "upper(x)" "substr(x, 1, 1)" "real(x)" "string(s)" "cond(s, 1, 2)" "max(s, 1)" "inlist(s, 1, 2)" "x[s]" "abs(s)" "strpos(s, 1)" "mdy(s, 1, 2000)" "L.s" {
    capture noisily gen z = `e'
    display "    rc = " _rc
    capture confirm variable z
    if _rc == 0 {
        display "    Z WAS CREATED"
        drop z
    }
}
capture noisily gen z = x == "a"
display "    rc = " _rc
capture noisily gen z = cond(x, "a", 2)
display "    rc = " _rc
capture noisily gen z = inrange(x, "a", "b")
display "    rc = " _rc
capture noisily count if s > 0
display "    rc = " _rc
capture noisily keep if s
display "    rc = " _rc "  N = " _N
capture noisily summarize x if s == 2
display "    rc = " _rc
capture noisily replace x = "a"
display "    rc = " _rc "  x is still " x[1] " " x[2]
capture noisily replace s = 1
display "    rc = " _rc "  s is still " s[1]
capture noisily gen str3 z = 1
display "    rc = " _rc
capture noisily gen byte z = "a"
display "    rc = " _rc
capture noisily local q = "a" + 1
display "    rc = " _rc
* what is not a mismatch
gen z1 = strlen(s) + x
gen z2 = s > "a"
gen z3 = missing(s) + missing(x)
gen z4 = cond(x > 1, "big", "small")
gen z5 = inlist(s, "ab", "cd") + inrange(x, 1, 2)
gen z6 = s * 3
gen z7 = 2 * s + "!"
list
display "ab" * 3 "|" strlen("q" * 0) "|" strlen("xyz" * 4)

* missing as a condition
clear
set obs 4
gen f = _n - 2
replace f = . in 4
count if f
count if !f
count if f > 0
gen c3 = cond(f, 1, 0)
gen c4 = cond(f, 1, 0, 9)
gen a = f & 1
gen o = f | 0
gen n = !f
list
if f[4] {
    display "a missing value is true in a block if"
}
else {
    display "A MISSING VALUE IS FALSE IN A BLOCK IF"
}
if !f[4] {
    display "NOT MISSING IS TRUE"
}
keep if f
display "keep if f: N = " _N

* long text
local h "c1"
forvalues j = 2/900 {
    local h "`h' c`j'"
}
local nw : word count `h'
display "macro of `nw' words: length " strlen("`h'") ", c900 at " strpos("`h'", "c900")
global gh "`h'"
display "global: " strlen("$gh")
local e = "`h'" + "!"
display "from an expression: " strlen("`e'")
scalar sc = "`h'"
display "string scalar: " strlen(sc)
clear
set obs 1
forvalues j = 1/900 {
    quietly gen c`j' = `j'
}
capture noisily keep `h'
display "    rc = " _rc "  variables: " c(k)
local few "c1"
forvalues j = 2/300 {
    local few "`few' c`j'"
}
keep `few'
display "a list of 1,391 characters: variables: " c(k)
capture noisily display "`: word 3 of a b c'"
display "    rc = " _rc
* a string for the condition of a block if stops the do-file
if "abc" {
    display "NEVER"
}
display "NEVER REACHED"
