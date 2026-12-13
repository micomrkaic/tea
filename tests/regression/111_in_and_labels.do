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
* a range that ends before the first row has no row
count in 1/-300
* beyond the data: no row, and no error (Stata's answer is in block x2 of
* the comparison)
count in 250/260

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
