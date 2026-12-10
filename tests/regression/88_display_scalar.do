* 88_display_scalar — display elements, formats and directives; scalars.
* Before v1.6.65 display wrote any element it could not evaluate exactly as
* typed (a misspelled name, an unset result, a %format), _newline and
* _column() did nothing useful, and a scalar could be stored but not used.
sysuse grunfeld, clear
* several values, expressions made of several words
display 1 2 3
display 2 + 2 " and " 3*3
display "a" + "b" "c"
display "N = " _N "  first = " invest[1]
* formats
display %9.2f 3.14159 "|" %-9.2f 3.14159 "|" %09.2f 3.14159 "|"
display %12.0g 1/3 "|" %10.3e 12345.678 "|" %12.2fc 1234567.891 "|"
display %-8s "ab" "|" %8s "ab" "|"
display %td 22000 " " %tm 720 " " %tq 240 " " %ty 2020
display %9.2f . "|" %5.1f .a "|"
quietly summarize invest
display "mean = " %12.4f r(mean) "   sd = " %12.4f r(sd)
* directives
display "one" _newline "two" _n(2) "four"
display "x" _column(10) "y" _col(20) "z"
display "p" _skip(3) "q"
display _dup(10) "=-" _dup(3) 7
display "same " _continue
display "line"
display as text "plain " as result 42 in red " red"
* _n in arithmetic is the observation number
display _n + 1
* errors, not echoes
capture noisily display nosuchvariable
display "unknown name: rc=" _rc
capture noisily display "a" nosuchthing "b"
display "unknown name between strings: rc=" _rc
capture noisily display %9.2z 3
display "unknown format: rc=" _rc
capture noisily display %9.2f "text"
display "numeric format, string value: rc=" _rc
capture noisily display %9.2f
display "format with nothing after it: rc=" _rc
capture noisily local bad = nosuchvariable + 1
display "local from a bad expression: rc=" _rc
* scalars
scalar a = 7
scalar b = a/3
scalar s = "tea"
display a "  " %8.5f b "  " s "  " scalar(a) + 1
gen x = a*2 in 1/2
display "x[1] = " x[1]
scalar list
* a variable of the same name wins; scalar() reaches the scalar
scalar invest = -1
display (invest == scalar(invest)) "  " scalar(invest)
scalar drop a
capture noisily display a
display "dropped scalar: rc=" _rc
capture noisily scalar c = nosuch + 1
display "scalar from a bad expression: rc=" _rc
* stored string results are strings
quietly regress invest value
display e(cmd) "  " e(depvar)
display ("regress" == e(cmd))
