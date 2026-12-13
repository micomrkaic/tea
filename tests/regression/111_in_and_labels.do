* 111_in_and_labels
* v1.6.102, two faults found beside the graph work:
* 1. a negative number in an in range counts from the end (in -5/l is the
*    last five rows).  It was no bound at all: in -5/l was every row.
* 2. sysuse NAME, clear and import ..., clear drop the value labels of the
*    data they replace, as use does.  They stayed, and label define of
*    the same name failed.
sysuse grunfeld, clear
count in -5/l
count in f/-196
count in L
count in F/L
count in -3
count in 3
count in 5/10
summarize invest in -5/l
list year in -2/l
quietly summarize year in -20/-11
display r(N) " " r(min) " " r(max)
* v1.6.103: a range that is not within the data is an error, 198, as in
* Stata (run 28).  Until then it selected no row, or was read as another
* range, and the command went on.
capture noisily count in 250/260
display "rc = " _rc
capture noisily summarize invest in 190/260
display "rc = " _rc
capture noisily list invest in 201
display "rc = " _rc
capture noisily count in 0/5
display "rc = " _rc
capture noisily count in 10/5
display "rc = " _rc
capture noisily count in 1/-300
display "rc = " _rc
capture noisily generate z = 1 in 190/210
display "rc = " _rc
capture confirm variable z
display "z was not made: " (_rc != 0)
capture noisily tabulate firm in 150/250
display "rc = " _rc
capture noisily count in abc
display "rc = " _rc
count in 200
* where in is no range of rows, nothing changes
foreach v in invest value {
    quietly summarize `v' in 1/10
    display "`v' " r(N)
}
display "a word in a string"

label define size 0 "Small" 1 "Big"
sysuse grunfeld, clear
label define size 0 "S" 1 "B"
label list
export delimited using /tmp/t111.csv, replace
import delimited using /tmp/t111.csv, clear
capture noisily label define size 0 "s" 1 "b"
display "rc = " _rc
label list
capture erase /tmp/t111.csv
