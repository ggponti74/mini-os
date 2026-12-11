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
    cmpb $'b', (%edx)
    je .bad_pointer_probe
    cmpb $'w', (%edx)
    je .write_protect_probe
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

.demand_probe:
    /* Touch a previously unmapped BSS/heap page: it must start zeroed. */
    mov $0x004F0000, %edi
    cmpb $0, (%edi)
    jne .demand_failed
    movb $0x5A, (%edi)
    cmpb $0x5A, (%edi)
    jne .demand_failed
    mov $4, %eax
    mov $1, %ebx
    call 4f
4:  pop %ecx
    add $(demand_message - 4b), %ecx
    mov $demand_length, %edx
    int $0x80
    xor %eax, %eax
    ret
.demand_failed:
    mov $93, %eax
    ret

.stack_probe:
    /* Walk down 20 pages, touching each one to exercise bounded growth. */
    mov %esp, %edi
    mov $20, %ecx
.stack_probe_loop:
    sub $4096, %esp
    movb $0xA5, (%esp)
    loop .stack_probe_loop
    mov %edi, %esp
    mov $4, %eax
    mov $1, %ebx
    call 5f
5:  pop %ecx
    add $(stack_message - 5b), %ecx
    mov $stack_length, %edx
    int $0x80
    xor %eax, %eax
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
    .ascii "ring3-smoke: demand-loaded text/rodata and syscall return OK\n"
.set success_length, . - success_message
bad_pointer_message:
    .ascii "ring3-smoke: supervisor pointer rejected OK\n"
.set bad_pointer_length, . - bad_pointer_message
demand_message:
    .ascii "ring3-smoke: demand-zero page allocation OK\n"
.set demand_length, . - demand_message
stack_message:
    .ascii "ring3-smoke: bounded user stack growth OK\n"
.set stack_length, . - stack_message

.section .note.GNU-stack,"",@progbits
d', (%edx)
    je .demand_probe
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

.demand_probe:
    /* Touch a previously unmapped BSS/heap page: it must start zeroed. */
    mov $0x004F0000, %edi
    cmpb $0, (%edi)
    jne .demand_failed
    movb $0x5A, (%edi)
    cmpb $0x5A, (%edi)
    jne .demand_failed
    mov $4, %eax
    mov $1, %ebx
    call 4f
4:  pop %ecx
    add $(demand_message - 4b), %ecx
    mov $demand_length, %edx
    int $0x80
    xor %eax, %eax
    ret
.demand_failed:
    mov $93, %eax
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
    .ascii "ring3-smoke: demand-loaded text/rodata and syscall return OK\n"
.set success_length, . - success_message
bad_pointer_message:
    .ascii "ring3-smoke: supervisor pointer rejected OK\n"
.set bad_pointer_length, . - bad_pointer_message
demand_message:
    .ascii "ring3-smoke: demand-zero page allocation OK\n"
.set demand_length, . - demand_message

.section .note.GNU-stack,"",@progbits
s', (%edx)
    je .stack_probe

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

.demand_probe:
    /* Touch a previously unmapped BSS/heap page: it must start zeroed. */
    mov $0x004F0000, %edi
    cmpb $0, (%edi)
    jne .demand_failed
    movb $0x5A, (%edi)
    cmpb $0x5A, (%edi)
    jne .demand_failed
    mov $4, %eax
    mov $1, %ebx
    call 4f
4:  pop %ecx
    add $(demand_message - 4b), %ecx
    mov $demand_length, %edx
    int $0x80
    xor %eax, %eax
    ret
.demand_failed:
    mov $93, %eax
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
    .ascii "ring3-smoke: demand-loaded text/rodata and syscall return OK\n"
.set success_length, . - success_message
bad_pointer_message:
    .ascii "ring3-smoke: supervisor pointer rejected OK\n"
.set bad_pointer_length, . - bad_pointer_message
demand_message:
    .ascii "ring3-smoke: demand-zero page allocation OK\n"
.set demand_length, . - demand_message

.section .note.GNU-stack,"",@progbits
