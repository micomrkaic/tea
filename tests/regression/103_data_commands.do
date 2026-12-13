* 103_data_commands
* append, levelsof, ds, tempvar, input (v1.6.91)
display "=== 1. input ==="
* v1.6.92, after run 19 of the comparison: the input line is checked
* where it stands, and when new variables go beside rows that are there
* input reads one row for each and ends by itself, with no `end'.
clear
* a row that does not read: nothing is made
capture noisily input z
1
two
end
display "rc = " _rc
capture confirm variable z
display "z was not made: rc = " _rc
capture noisily input z1 z2
1 2 3
end
display "rc = " _rc
capture noisily input z1 z2
1
end
display "rc = " _rc
* a faulty input line is an error there, and no rows follow it
capture noisily input str4
display "rc = " _rc
capture noisily input
display "rc = " _rc
input str8 name age float w
alice 30 1.5
"bob b" 41 .

carol . 2.25
end
list
describe
save /tmp/tea_reg103_a, replace
clear
input str12 name age str3 sex
dave 50 m
erin, 61, f
end
save /tmp/tea_reg103_b, replace
* new variables beside the rows there are: two rows, and no end
input byte k str2 code
1 aa
2 bb
display "input has ended: N = " _N
list
* an end before the rows are all given leaves the rest missing
input m
9
end
list name m
drop m
* rows below, no variable named
input
frank 70 m 3 cc
end
list
capture noisily input age
display "a variable that exists: rc = " _rc ", N = " _N
forvalues i = 1/1 {
    capture noisily input q
}
display "rc = " _rc

display "=== 2. append ==="
use /tmp/tea_reg103_a, clear
append using /tmp/tea_reg103_b, generate(src)
list
describe
* two files, quietly; a file to nothing
use /tmp/tea_reg103_a, clear
quietly append using /tmp/tea_reg103_a /tmp/tea_reg103_b
display "N = " _N
clear
append using /tmp/tea_reg103_a
display "N = " _N
* keep()
use /tmp/tea_reg103_a, clear
append using /tmp/tea_reg103_b, keep(name)
capture confirm variable sex
display "sex not brought: rc = " _rc ", N = " _N
* a string here, a number there
clear
input name
7
end
capture noisily append using /tmp/tea_reg103_b
display "rc = " _rc ", N = " _N
append using /tmp/tea_reg103_b, force
list
* errors
capture noisily append /tmp/tea_reg103_b
display "rc = " _rc
capture noisily append using /tmp/tea_reg103_nosuch
display "rc = " _rc
capture noisily append using /tmp/tea_reg103_b, generate(name)
display "rc = " _rc
capture noisily append using /tmp/tea_reg103_b, keep(nosuch)
display "rc = " _rc
capture noisily append using
display "rc = " _rc

display "=== 3. levelsof ==="
use /tmp/tea_reg103_a, clear
quietly append using /tmp/tea_reg103_b /tmp/tea_reg103_a
levelsof age
display "r(r) = " r(r) "  [`r(levels)']"
levelsof name, local(nm)
display `"[`nm']"'
levelsof name, clean
levelsof name, clean separate(,)
levelsof sex
levelsof sex, missing
levelsof w, missing
levelsof age if age > 35, local(big)
foreach a of local big {
    display "age `a'"
}
generate double third = age/3
levelsof third
quietly levelsof age in 1/2
display "[`r(levels)']"
levelsof age if age > 1000
display "none: r(r) = " r(r) " [`r(levels)']"
capture noisily levelsof age w
display "rc = " _rc
capture noisily levelsof nosuch
display "rc = " _rc

display "=== 4. ds ==="
ds
display "[`r(varlist)']"
ds, has(type string)
display "[`r(varlist)']"
ds, not(type string)
ds a* w
quietly ds n*
display "[`r(varlist)']"
capture noisily ds, has(format %9s)
display "rc = " _rc

display "=== 5. tempvar ==="
tempvar t1 t2
generate `t1' = age*2
generate `t2' = 1
display "the names: `t1' `t2'"
quietly summarize `t1'
display "sum = " r(sum)
* a do-file's temporary variables go when it ends
do tests/fixtures/tempvar_sub.do
ds
capture noisily tempvar
display "rc = " _rc
capture erase /tmp/tea_reg103_a.dta
capture erase /tmp/tea_reg103_b.dta
