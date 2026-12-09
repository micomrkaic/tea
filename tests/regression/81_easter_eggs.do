* Hidden replies.  Each one is still an error: the return code is
* nonzero, so a do-file that uses one stops as on any unknown command.
capture noisily coffee
display _rc
capture noisily tea
display _rc
capture noisily sudo regress y x
display _rc
capture noisily sysuse auto
display _rc
capture noisily help tea
display _rc
* an ordinary unknown command is unchanged
capture noisily frobnicate
display _rc
