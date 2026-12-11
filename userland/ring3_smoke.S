.section .text.start,"ax"
.global _start
#ifdef __ELF__
.type _start, @function
#endif

_start:
    /* The loader enters with the standard cdecl frame: return, argc, argv. */
    mov 4(%esp), %eax
    cmp $2, %eax
    jl .normal

    mov 8(%esp), %edx
    mov 4(%edx), %edx
    cmpb $'i', (%edx)
    je .io_probe
    cmpb $'f', (%edx)
    je .fault_probe
    cmpb 

.normal:
    mov $4, %eax              /* SYS_WRITE */
    mov $1, %ebx              /* stdout */
    call 1f
1:  pop %ecx
    add $(success_message - 1b), %ecx
    mov $success_length, %edx
    int $0x80
    xor %eax, %eax
    ret

.io_probe:
    /* The TSS I/O bitmap must deny this instruction at CPL3. */
    inb $0x80, %al
    mov $90, %eax              /* Reaching here means protection failed. */
    ret

.write_protect_probe:
    /* The loader maps this text page user-readable but not user-writable. */
    call 3f
3:  pop %edi
    add $(_start - 3b), %edi
    movb $0x90, (%edi)
    mov $92, %eax              /* Reaching here means text was writable. */
    ret

.fault_probe:
    ud2                        /* Must terminate only this application. */

.bad_pointer_probe:
    /* SYS_WRITE to supervisor-only memory must fail with -EFAULT. */
    mov $4, %eax
    mov $1, %ebx
    mov $0x00300000, %ecx
    mov $1, %edx
    int $0x80
    cmp $-14, %eax
    jne .bad_pointer_failed

    mov $4, %eax
    mov $1, %ebx
    call 2f
2:  pop %ecx
    add $(bad_pointer_message - 2b), %ecx
    mov $bad_pointer_length, %edx
    int $0x80
    xor %eax, %eax
    ret

.bad_pointer_failed:
    mov $91, %eax
    ret

.section .rodata
success_message:
    .ascii "ring3-smoke: syscall and normal return OK\n"
.set success_length, . - success_message
bad_pointer_message:
    .ascii "ring3-smoke: supervisor pointer rejected OK\n"
.set bad_pointer_length, . - bad_pointer_message

.section .note.GNU-stack,"",@progbits
b', (%edx)
    je .bad_pointer_probe
    cmpb 

.normal:
    mov $4, %eax              /* SYS_WRITE */
    mov $1, %ebx              /* stdout */
    call 1f
1:  pop %ecx
    add $(success_message - 1b), %ecx
    mov $success_length, %edx
    int $0x80
    xor %eax, %eax
    ret

.io_probe:
    /* The TSS I/O bitmap must deny this instruction at CPL3. */
    inb $0x80, %al
    mov $90, %eax              /* Reaching here means protection failed. */
    ret

.fault_probe:
    ud2                        /* Must terminate only this application. */

.bad_pointer_probe:
    /* SYS_WRITE to supervisor-only memory must fail with -EFAULT. */
    mov $4, %eax
    mov $1, %ebx
    mov $0x00300000, %ecx
    mov $1, %edx
    int $0x80
    cmp $-14, %eax
    jne .bad_pointer_failed

    mov $4, %eax
    mov $1, %ebx
    call 2f
2:  pop %ecx
    add $(bad_pointer_message - 2b), %ecx
    mov $bad_pointer_length, %edx
    int $0x80
    xor %eax, %eax
    ret

.bad_pointer_failed:
    mov $91, %eax
    ret

.section .rodata
success_message:
    .ascii "ring3-smoke: syscall and normal return OK\n"
.set success_length, . - success_message
bad_pointer_message:
    .ascii "ring3-smoke: supervisor pointer rejected OK\n"
.set bad_pointer_length, . - bad_pointer_message

.section .note.GNU-stack,"",@progbits
w', (%edx)
    je .write_protect_probe

.normal:
    mov $4, %eax              /* SYS_WRITE */
    mov $1, %ebx              /* stdout */
    call 1f
1:  pop %ecx
    add $(success_message - 1b), %ecx
    mov $success_length, %edx
    int $0x80
    xor %eax, %eax
    ret

.io_probe:
    /* The TSS I/O bitmap must deny this instruction at CPL3. */
    inb $0x80, %al
    mov $90, %eax              /* Reaching here means protection failed. */
    ret

.fault_probe:
    ud2                        /* Must terminate only this application. */

.bad_pointer_probe:
    /* SYS_WRITE to supervisor-only memory must fail with -EFAULT. */
    mov $4, %eax
    mov $1, %ebx
    mov $0x00300000, %ecx
    mov $1, %edx
    int $0x80
    cmp $-14, %eax
    jne .bad_pointer_failed

    mov $4, %eax
    mov $1, %ebx
    call 2f
2:  pop %ecx
    add $(bad_pointer_message - 2b), %ecx
    mov $bad_pointer_length, %edx
    int $0x80
    xor %eax, %eax
    ret

.bad_pointer_failed:
    mov $91, %eax
    ret

.section .rodata
success_message:
    .ascii "ring3-smoke: syscall and normal return OK\n"
.set success_length, . - success_message
bad_pointer_message:
    .ascii "ring3-smoke: supervisor pointer rejected OK\n"
.set bad_pointer_length, . - bad_pointer_message

.section .note.GNU-stack,"",@progbits
