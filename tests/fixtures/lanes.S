.text
.globl read_high
.type read_high, @function
read_high:
    mov $0x12345678, %eax
    movzbl %ah, %eax
    ret
.size read_high, .-read_high

.globl vector_roundtrip
.type vector_roundtrip, @function
vector_roundtrip:
    mov $42, %eax
    movd %eax, %xmm1
    xor %eax, %eax
    movaps %xmm1, %xmm0
    movd %xmm0, %eax
    ret
.size vector_roundtrip, .-vector_roundtrip

.globl extract_byte
.type extract_byte, @function
extract_byte:
    mov %rdi, %rax
    movzbl %ah, %eax
    ret
.size extract_byte, .-extract_byte

.globl extract_bit
.type extract_bit, @function
extract_bit:
    mov %rdi, %rax
    movzbl %ah, %eax
    and $1, %eax
    add $84, %eax
    ret
.size extract_bit, .-extract_bit

.globl clear_high
.type clear_high, @function
clear_high:
    mov %edi, %eax
    ret
.size clear_high, .-clear_high

.globl scalar_single
.type scalar_single, @function
scalar_single:
    movd %edi, %xmm1
    movss %xmm1, %xmm2
    movss %xmm2, -8(%rsp)
    movss -8(%rsp), %xmm0
    movq %xmm0, %rax
    ret
.size scalar_single, .-scalar_single

.globl scalar_double
.type scalar_double, @function
scalar_double:
    movq %rdi, %xmm1
    movsd %xmm1, %xmm2
    movsd %xmm2, -8(%rsp)
    movsd -8(%rsp), %xmm0
    movq %xmm0, %rax
    ret
.size scalar_double, .-scalar_double

.macro chain name, op, flag=
.globl \name
.type \name, @function
\name:
    mov %rdi, %rax
    stc
    \op %rsi, %rax
.ifnb \flag
    \flag %al
    movzbl %al, %eax
.endif
    ret
.size \name, .-\name
.endm

chain sub_one, sbb
chain add_one, adc
chain borrow_out, sbb, setb
chain carry_out, adc, setb
chain sub_equal, sbb, setz
chain add_overflow, adc, seto
chain sub_overflow, sbb, seto
.section .note.GNU-stack,"",@progbits
