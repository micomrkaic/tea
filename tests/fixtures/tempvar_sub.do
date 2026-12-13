tempvar s
generate `s' = 5
quietly ds
display "inside the do-file: `r(varlist)'"
