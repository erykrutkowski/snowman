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
