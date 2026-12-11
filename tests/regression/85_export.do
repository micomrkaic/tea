* 85_export — export delimited and export excel.
* Before v1.6.65: numbers were written through the display format
* (1234.5678 became 1235), a varlist and if/in were ignored, export
* excel wrote CSV text into the .xlsx, and `replace' was an error
* raised after the file had been written.
clear
set obs 4
gen x = 1234.5678 + _n/3
gen long big = 123456789 + _n
gen y = .
replace y = 0.1 in 2
replace y = .b in 3
gen str8 s = "a,b <&>"
replace s = "" in 4
label variable x "The X"
shell rm -f /tmp/tea_reg85.csv /tmp/tea_reg85.xlsx
export delimited using /tmp/tea_reg85.csv
capture noisily export delimited using /tmp/tea_reg85.csv
display "second export without replace: rc=" _rc
import delimited using /tmp/tea_reg85.csv, clear
* a format is given: with none, display shows a nine-digit number as
* 1.235e+08 (Stata's %10.0g, v1.6.83), which would hide the digits tested
display "big[4] = " %12.0g big[4]
display "x[1] survives the trip: " (abs(x[1] - (1234.5678 + 1/3)) < 1e-12)
* a varlist and if
clear
set obs 4
gen x = 1234.5678 + _n/3
gen str8 s = "a,b <&>"
gen k = _n
export delimited x s using /tmp/tea_reg85.csv if k >= 3, replace
import delimited using /tmp/tea_reg85.csv, clear
describe
count
* excel: a real workbook, read back by tea's own reader
clear
set obs 3
gen x = 1234.5678 + _n/3
gen str8 s = "a,b <&>"
gen k = _n
export excel using /tmp/tea_reg85.xlsx, firstrow(variables) replace
import excel using /tmp/tea_reg85.xlsx, firstrow clear
describe
display "x[3] survives the trip: " (abs(x[3] - (1234.5678 + 1)) < 1e-12) "   s[1] = [" s[1] "]"
capture noisily export excel using /tmp/tea_reg85.xlsx
display "existing workbook without replace: rc=" _rc
capture noisily export something using /tmp/tea_reg85.csv
display "unknown kind: rc=" _rc
shell rm -f /tmp/tea_reg85.csv /tmp/tea_reg85.xlsx
