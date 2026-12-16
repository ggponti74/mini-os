.section .text.start,"ax"
.global _start
.type _start, @function

_start:
    xor %eax, %eax
    ret

.size _start, .-_start
.section .note.GNU-stack,"",@progbits
