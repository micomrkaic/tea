* 92_foreach_word — foreach over a local, a global, a numlist, a list
* with quoted elements; the word extended macro function (v1.6.69).
* `foreach x of local L' and `of numlist' used to run the body zero
* times without a word.
local fruit apple pear "blood orange"
foreach f of local fruit {
    display "local: [`f']"
}
global G "u v"
foreach x of global G {
    display "global: [`x']"
}
foreach n of numlist 1/3 10(5)20 7 3/1 {
    display "numlist: `n'"
}
foreach pair in "a b" c "d e f" {
    display "in: [`pair']"
}
foreach x of newlist p q {
    display "newlist: `x'"
}
local n : word count `fruit'
local w2 : word 2 of `fruit'
local w3 : word 3 of `fruit'
local w9 : word 9 of `fruit'
display "count = `n'  second = `w2'  third = [`w3']  ninth = [`w9']"
sysuse grunfeld, clear
foreach v of varlist inv* value {
    display "varlist: `v'"
}
* what foreach refuses
capture noisily local x : word of a b
display "word without a number: rc = " _rc
capture noisily local x : piece 1 of a b
display "unknown extended function: rc = " _rc
* c() values as macros: `c(N)' expanded to nothing before v1.6.73
clear
set obs 7
gen x = _n
display "c(N) as a macro: [`c(N)'] c(k): [`c(k)']"
local half = `c(N)'/2
display "half of N: `half'"
display "c(pi) as a macro: " %8.6f `c(pi)'
display "c(tea_version) is not empty: " ("`c(tea_version)'" != "") "  as an expression: " (c(tea_version) != "")
* a c() value tea does not have is an error (Stata gives an empty
* string): macro form and expression form, and wherever macros expand
capture noisily display "[`c(username)']"
display "macro form: rc = " _rc
capture noisily display c(username)
display "expression form: rc = " _rc
capture local d "`c(hostname)'"
display "under capture: rc = " _rc "  d = [`d']"
capture noisily foreach w in a `c(rmsg)' {
    display "never"
}
display "foreach list: rc = " _rc
capture noisily forvalues i = 1/`c(maxvar)' {
    display "never"
}
display "forvalues range: rc = " _rc
capture noisily bysort `c(username)': gen z = _n
display "by prefix: rc = " _rc
local nm username
capture noisily display "`c(`nm')'"
display "name from a macro: rc = " _rc
if "`c(N)'" == "7" {
    display "a known c() value in an if condition"
}
display "c(username) inside a string is text"
* the c() values tea has besides N, k and pi (v1.6.75); the values
* change from run to run, so only their shape is shown
local cd "`c(current_date)'"
display "current_date: length " strlen("`cd'") "  blanks " (substr("`cd'",3,1)==" ") (substr("`cd'",7,1)==" ") "  year from 2026 " (real(substr("`cd'",8,4)) >= 2026)
display "  month is a month: " (strpos("JanFebMarAprMayJunJulAugSepOctNovDec", substr("`cd'",4,3)) > 0) "  same in an expression: " (c(current_date) == "`cd'")
display "current_time: length " strlen(c(current_time)) "  colons " (substr("`c(current_time)'",3,1)==":") (substr("`c(current_time)'",6,1)==":")
display "pwd: starts with a slash " (substr("`c(pwd)'",1,1)=="/") "  same in an expression: " ("`c(pwd)'" == c(pwd))
display "os is one of three: " (c(os)=="Unix" | c(os)=="MacOSX" | c(os)=="Windows") "  dirsep: [`c(dirsep)'] [" c(dirsep) "]"
local stamp = c(current_date) + " " + c(current_time)
display "date and time joined: length " strlen("`stamp'")
local nm dirsep
display "name from a macro: [`c(`nm')']  in an =exp macro: `=strlen(c(dirsep))' `=c(N)+c(k)'"
if c(dirsep) == "/" & "`c(os)'" != "" {
    display "both forms in an if condition"
}
foreach v of varlist nosuch {
    display "never"
}
