* 94_import_text_columns
* (1) A column of a delimited file with one cell that is not a number is
*     text, and its other cells keep the text they have in the file.
*     Until v1.6.75 the cells read before the first text cell were
*     written back from the numbers: 001 -> 1, 02138 -> 2138, a 12-digit
*     identifier -> 1.23457e+11.  No message.
* (2) What is a number: digits, sign, decimal point, exponent, blanks
*     around, and a period by itself (a missing value).  Not inf, not
*     nan, not NA.  (All as Stata does: run 10.)
* (3) Rows with more fields than the header get new variables; rows with
*     fewer get missing values.  More than 512 columns are read.
* (4) A text cell of a workbook makes its column a string even when it
*     looks like a number.
* (5) export delimited / export excel write a long string whole (it was
*     cut at 2099 characters).
clear
quietly cd /tmp
file open fh using /tmp/t94a.csv, write replace
file write fh "id,code,zip,big,x,sci,q,sp,dot,na,mix,late,infc,nanc" _n
file write fh `"1,001,02138,123456789012,1.50,1e3,"7", 4,.,NA,5,,1,1"' _n
file write fh `"2,002,10001,123456789013,2,2.5e-1,"8",5 ,2,3,x,,2,2"' _n
file write fh `"3,A01,N/A,123456789014,-3,3E2,"9",6,3,4,7,,inf,nan"' _n
file write fh `"4,004,00501,x9,y,4,"10",7,4,5,8,9,4,4"' _n
file close fh
import delimited /tmp/t94a.csv, clear
describe
list, noobs
display "sci adds up to " sci[1] + sci[2] + sci[3] + sci[4] "; late: " late[1] " " late[4]

* ragged rows
file open fh using /tmp/t94b.csv, write replace
file write fh "a,b" _n
file write fh "1,2,3,extra" _n
file write fh "4,5," _n
file write fh "6" _n
file close fh
import delimited /tmp/t94b.csv, clear
describe
list

* 600 columns, text in the last one after a number
file open fh using /tmp/t94c.csv, write replace
file write fh "c1"
forvalues j = 2/600 {
    file write fh ",c`j'"
}
file write fh _n "1"
forvalues j = 2/600 {
    file write fh ",`j'"
}
file write fh _n "2"
forvalues j = 2/600 {
    file write fh ",`j'"
}
file write fh "x" _n
file close fh
import delimited /tmp/t94c.csv, clear
display "600 columns: k = " c(k) "  c600: [" c600[1] "] [" c600[2] "]  c599 + c1 = " c599[2] + c1[1]

* a workbook
clear
set obs 3
gen str3 code = "00" + string(_n)
gen n = _n
gen str1 mixed = cond(_n == 3, "x", string(_n))
quietly export excel /tmp/t94d.xlsx, replace firstrow(variables)
import excel /tmp/t94d.xlsx, clear firstrow
describe
list
import excel /tmp/t94d.xlsx, clear firstrow cellrange(A1:B3)
describe
list

* long strings out and back
clear
set obs 2
gen s = "abcdefghij"
forvalues i = 1/9 {
    quietly replace s = s + s
}
quietly replace s = "short, with a comma" in 2
gen n0 = strlen(s)
quietly export delimited /tmp/t94e.csv, replace
quietly export excel /tmp/t94e.xlsx, replace firstrow(variables)
import delimited /tmp/t94e.csv, clear
gen n1 = strlen(s)
list n0 n1
import excel /tmp/t94e.xlsx, clear firstrow
gen n2 = strlen(s)
list n0 n2
