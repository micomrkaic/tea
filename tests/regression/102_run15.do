* 102_run15
* Run 15 of the comparison with Stata, and three rulings (v1.6.88).
*  (1) summarize: the sum, the mean and the variance are the exactly
*      rounded ones (29191.65, not 29191.64999999998), also for a
*      variable with a large mean and a small spread
*  (2) xtabond is refused without noconstant (ruling); its one-step
*      standard errors lose a factor sqrt(2), its two-step ones are the
*      conventional ones (both are in test 101 and 76)
*  (3) xtivreg, fe reports the constant
*  (4) while (ruling)
*  (5) a stored result that is not a number is missing, not `nan'
display "=== 1. summarize, to the last digit ==="
sysuse grunfeld, clear
quietly summarize invest
display "[" %18.0g r(sum) "] [" %18.0g r(mean) "] [" %18.0g r(Var) "] [" %18.0g r(sd) "]"
quietly summarize value
display "[" %18.0g r(sum) "] [" %18.0g r(mean) "]"
* 1e9 plus the years: the variance is that of the years
generate double big = 1e9 + year
quietly summarize year
display "year: [" %18.0g r(Var) "]"
quietly summarize big
display "big:  [" %18.0g r(Var) "] [" %18.0g r(mean) "]"
* thirds: the sum of 1/3, 2/3, 1 is 2
clear
set obs 3
generate double x = _n/3
quietly summarize x
display "[" %18.0g r(sum) "] [" %18.0g r(mean) "] [" %18.0g r(Var) "]"
* weights
sysuse grunfeld, clear
quietly summarize invest [aweight = capital]
display "aweight: [" %18.0g r(sum_w) "] " %12.6f r(mean) " " %12.5f r(sd)
generate int fw = 1 + mod(_n, 3)
quietly summarize invest [fweight = fw]
display "fweight: N = " r(N) "  " %12.6f r(mean) " " %12.5f r(sd)
* one observation, none: missing values that display can read (r(sd)
* was stored as the text nan: "variable nan not found")
quietly summarize invest in 1/1
display "one: [" %18.0g r(sum) "] sd = " r(sd) " Var = " r(Var)
quietly summarize invest if invest < 0
display "none: N = " r(N) " mean = " r(mean)
summarize invest value, detail

display "=== 2. xtabond wants noconstant ==="
quietly xtset firm year
capture noisily xtabond invest value, lags(1)
display "rc = " _rc

display "=== 3. xtivreg, fe: the constant ==="
generate double lv = L.value
quietly xtivreg invest capital (value = lv), fe
display "b: " %9.5f _b[value] " " %9.5f _b[capital] " " %10.4f _b[_cons]
display "se: " %9.5f _se[value] " " %10.4f _se[_cons]

display "=== 4. while ==="
local i = 0
local s = 0
while `i' < 5 {
    local ++i
    local s = `s' + `i'
}
display "i = `i', s = `s'"
scalar k = 10
while k > 7 {
    scalar k = k - 1
}
display "k = " k
while 0 {
    display "not shown"
}
local a = 0
while `a' < 2 {
    local ++a
    local b = 0
    while `b' < 2 {
        local ++b
        display "a = `a', b = `b'"
    }
}
capture noisily while 1
display "no brace: rc = " _rc
local n = 0
capture noisily {
    while 1 {
        local ++n
        if `n' == 3 {
            display _b[nosuch]
        }
    }
}
display "an error in the body ends the loop: rc = " _rc ", n = `n'"
capture noisily {
    while nosuchvar > 1 {
        display "not shown"
    }
}
display "an error in the condition: rc = " _rc
