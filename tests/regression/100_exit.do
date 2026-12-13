* 100_exit
* exit in a do-file ends that do-file; whoever ran it goes on (v1.6.86).
* Until v1.6.85 an exit at any depth ended the whole session, an exit
* inside a block was not seen until the block and the line after it had
* run, and a loop went on to its end.
* v1.6.89, after run 16 of the comparison: exit inside a loop ends the
* loop, and the line after the loop runs, as in Stata.  In an if block
* that is in no loop it ends the do-file.
* v1.6.90, after run 17: with loops inside loops, exit ends them all.
*  (1) exit in a do-file run with `do`: the lines after it do not run,
*      the caller's next line does
*  (2) exit inside a loop: the pass is not finished, no pass follows,
*      the do-file goes on; nested loops; with a code
*  (3) exit # : the do-file ends with that return code
*  (4) a do-file that runs a do-file that exits goes on
*  (5) a brace inside a string is text, not the start or end of a block
*      (it was counted: display "{" took the rest of the file into a
*      block that was never run)
*  (6) exit in a block of this file: nothing after it runs
tempname h
file open `h' using /tmp/tea_reg100_inner.do, write replace text
file write `h' "display 11" _n "exit" _n "display 12" _n
file close `h'
display "=== 1. exit ends the do-file ==="
do /tmp/tea_reg100_inner.do
display "the caller goes on"

display "=== 2. in a block, in a loop ==="
file open `h' using /tmp/tea_reg100_loop.do, write replace text
file write `h' "scalar k = 0" _n "forvalues i = 1/5 {" _n "scalar k = k + 1" _n "display k" _n
file write `h' "if k == 2 {" _n "display 21" _n "exit" _n "display 22" _n "}" _n "display 23" _n "}" _n "display 24" _n
file close `h'
do /tmp/tea_reg100_loop.do
display "k = " k
* loops inside loops: exit ends them all (Stata: 1 and 1)
file open `h' using /tmp/tea_reg100_nest.do, write replace text
file write `h' "scalar na = 0" _n "scalar nb = 0" _n "forvalues i = 1/3 {" _n "scalar na = na + 1" _n
file write `h' "foreach v in a b c {" _n "scalar nb = nb + 1" _n "exit" _n "}" _n "}" _n
file close `h'
do /tmp/tea_reg100_nest.do
display "outer passes " na ", inner passes " nb
* a loop of a do-file that is run from a loop: the exit ends the inner
* do-file's loop, and the loop that ran the do-file goes on
file open `h' using /tmp/tea_reg100_sub.do, write replace text
file write `h' "forvalues j = 1/3 {" _n "scalar sb = sb + 1" _n "exit" _n "}" _n "scalar sc = sc + 1" _n
file close `h'
scalar sa = 0
scalar sb = 0
scalar sc = 0
forvalues i = 1/3 {
    scalar sa = sa + 1
    do /tmp/tea_reg100_sub.do
}
display "outer passes " sa ", inner passes " sb ", lines after the inner loop " sc
* a while loop
file open `h' using /tmp/tea_reg100_while.do, write replace text
file write `h' "scalar w = 0" _n "while 1 {" _n "scalar w = w + 1" _n "if w == 3 exit" _n "}" _n "scalar w = w + 100" _n
file close `h'
do /tmp/tea_reg100_while.do
display "w = " w
* exit with a code in a loop: the loop ends with that return code
file open `h' using /tmp/tea_reg100_lcode.do, write replace text
file write `h' "scalar c = 0" _n "forvalues i = 1/3 {" _n "scalar c = c + 1" _n "exit 9" _n "}" _n "scalar c = 50" _n
file close `h'
capture do /tmp/tea_reg100_lcode.do
display "rc = " _rc ", c = " c
file open `h' using /tmp/tea_reg100_each.do, write replace text
file write `h' "foreach v in a b c {" _n "scalar k = k + 10" _n "if k > 20 exit" _n "}" _n "scalar k = -1" _n
file close `h'
do /tmp/tea_reg100_each.do
display "k = " k
file open `h' using /tmp/tea_reg100_quiet.do, write replace text
file write `h' "quietly {" _n "scalar k = 7" _n "exit" _n "scalar k = 8" _n "}" _n "scalar k = 9" _n
file close `h'
do /tmp/tea_reg100_quiet.do
display "k = " k

display "=== 3. exit with a code ==="
file open `h' using /tmp/tea_reg100_code.do, write replace text
file write `h' "scalar k = 31" _n "exit 7" _n "scalar k = 32" _n
file close `h'
capture do /tmp/tea_reg100_code.do
display "rc = " _rc ", k = " k
file open `h' using /tmp/tea_reg100_zero.do, write replace text
file write `h' "exit 0" _n
file close `h'
capture do /tmp/tea_reg100_zero.do
display "rc = " _rc

display "=== 4. nested ==="
file open `h' using /tmp/tea_reg100_outer.do, write replace text
file write `h' "do /tmp/tea_reg100_inner.do" _n "display 41" _n "do /tmp/tea_reg100_code.do" _n "display 42" _n
file close `h'
capture noisily do /tmp/tea_reg100_outer.do
display "rc = " _rc

capture erase /tmp/tea_reg100_inner.do
capture erase /tmp/tea_reg100_loop.do
capture erase /tmp/tea_reg100_nest.do
capture erase /tmp/tea_reg100_sub.do
capture erase /tmp/tea_reg100_while.do
capture erase /tmp/tea_reg100_lcode.do
capture erase /tmp/tea_reg100_each.do
capture erase /tmp/tea_reg100_quiet.do
capture erase /tmp/tea_reg100_code.do
capture erase /tmp/tea_reg100_zero.do
capture erase /tmp/tea_reg100_outer.do

display "=== 5. braces in strings ==="
local b "{"
display "[`b'] " strlen("`b'") " " strpos("a}b", "}")
display "{"
display "the line after it runs"
forvalues i = 1/2 {
    display "in a loop: } `i' {"
}
if 1 {
    display "an if block with a { inside"
}
else {
    display "not shown"
}

display "=== 6. exit in a loop of this file, then in an if block ==="
forvalues i = 1/3 {
    display "pass `i'"
    if `i' == 2 {
        display "leaving the loop"
        exit
        display "not shown: after exit in the block"
    }
    display "end of pass `i'"
}
display "after the loop: the do-file goes on"
if 1 {
    display "in an if block, in no loop"
    exit
    display "not shown: after exit"
}
display "not shown: after the if block"
