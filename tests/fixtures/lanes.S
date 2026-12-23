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

.macro product name, op, src, result
.globl \name
.type \name, @function
\name:
    mov %rdi, %rax
.ifc \result,both
    mov %rsi, %rdx
.endif
    \op \src
.ifc \result,both
    xor %rdx, %rax
.endif
.ifc \result,high
    mov %rdx, %rax
.endif
.ifc \result,high32
    mov %edx, %eax
.endif
.ifc \result,high16
    movzwl %dx, %eax
.endif
.ifc \result,word
    movzwl %ax, %eax
.endif
.ifc \result,overflow
    seto %al
    movzbl %al, %eax
.endif
.ifc \result,carry
    setc %al
    movzbl %al, %eax
.endif
    ret
.size \name, .-\name
.endm

product high_signed, imul, %rsi, high
product high_unsigned, mul, %rsi, high
product low_signed, imul, %rsi, low
product low_unsigned, mul, %rsi, low
product square_high, mul, %rax, high
product overflow_product, imul, %rsi, overflow
product carry_product, mul, %rsi, carry
product high_signed32, imul, %esi, high32
product high_unsigned32, mul, %esi, high32
product high_signed16, imul, %si, high16
product high_unsigned16, mul, %si, high16
product low_signed16, imul, %si, word
product low_unsigned16, mul, %si, word
product signed_byte, imul, %sil, word
product unsigned_byte, mul, %sil, word
product overflow_byte, imul, %sil, overflow
product carry_byte, mul, %sil, carry
product both_signed, imul, %rdx, both
product both_unsigned, mul, %rdx, both
product reverse_wide, bswap, %rax, low
product reverse_word, bswap, %eax, low
.section .note.GNU-stack,"",@progbits
