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
foreach v of varlist nosuch {
    display "never"
}
