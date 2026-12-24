.text
.global literal
.type literal, %function
literal:
    ldrsw x0, .Ldata
    ret
.Ldata:
    .word -23
.size literal, .-literal

.global after_pool
.type after_pool, %function
after_pool:
    mov w0, #42
    ret
.size after_pool, .-after_pool

.global negative_zero
.type negative_zero, %function
negative_zero:
    ldr s0, .Lsingle
    ret
.Lsingle:
    .word 0x80000000
.size negative_zero, .-negative_zero

.global payload
.type payload, %function
payload:
    ldr d0, .Ldouble
    ret
.Ldouble:
    .quad 0x7ff8000000000035
.size payload, .-payload

// Without mapping symbols these constants look like code. The table alone
// is not a function, and the static function starts after the second table.
.global table
.type table, %function
table:
    adr x8, .Ltable
    ldr w0, [x8, w0, uxtw #2]
    ret
.size table, .-table
.Ltable:
    .word 0, 1, 0x3fa73d75, 0xffffffff

.global last
.type last, %function
last:
    mov w0, #17
    ret
.size last, .-last
    .word 0, 0x40000000
hidden:
    add w0, w0, #29
    ret
