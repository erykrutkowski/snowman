/* The third input is either 0 or 1. Compare it to 1 to seed C. */
.text
.macro chain name, op, width, flag=
.global \name
.type \name, %function
\name:
    cmp w2, #1
    \op \width\()0, \width\()0, \width\()1
.ifnb \flag
    cset w0, \flag
.endif
    ret
.size \name, .-\name
.endm

chain sum64, adc, x
chain diff64, sbc, x
chain sum32, adcs, w
chain diff32, sbcs, w
chain sum_c, adcs, x, cs
chain diff_c, sbcs, x, cs
chain sum_v, adcs, w, vs
chain diff_v, sbcs, w, vs
chain sum_z, adcs, w, eq
chain diff_n, sbcs, x, mi
