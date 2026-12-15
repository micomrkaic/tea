* run by test 112: the arguments of a do-file, and its own locals
args first second third
display "[`first'] [`second'] [`third'] [`1'] [`3'] [`4'] [`5']"
display `"all of them: `0'"'
display "the caller's local, seen from here: [`mine']"
local leak 1
