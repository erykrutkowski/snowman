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
