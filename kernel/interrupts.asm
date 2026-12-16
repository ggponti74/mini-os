[bits 32]
%define SYS_EXIT 1
global idt_load
global isr_default_stub
global irq0_timer_stub
global irq1_keyboard_stub
global syscall_stub
global page_fault_stub

extern hal_timer_irq_handler
extern keyboard_handler
extern syscall_dispatch
extern exec_app_exit
extern exec_user_exit
extern exec_user_page_fault
extern exec_user_exception

; Load IDT table into CPU IDTR
idt_load:
    mov eax, [esp + 4]
    lidt [eax]
    ret

; Fallback handler for unhandled interrupts
isr_default_stub:
    cld
    pusha
    push ds
    push es
    push fs
    push gs

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    pop gs
    pop fs
    pop es
    pop ds
    popa
    iret

; IRQ0 PIT timer interrupt handler stub
irq0_timer_stub:
    cld
    pusha
    push ds
    push es
    push fs
    push gs

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    mov ebp, esp
    and esp, 0xFFFFFFF0
    call hal_timer_irq_handler
    mov esp, ebp

    pop gs
    pop fs
    pop es
    pop ds
    popa
    iret

; IRQ1 Keyboard interrupt handler stub
irq1_keyboard_stub:
    cld
    pusha
    push ds
    push es
    push fs
    push gs

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    mov ebp, esp
    and esp, 0xFFFFFFF0
    call keyboard_handler
    mov esp, ebp

    pop gs
    pop fs
    pop es
    pop ds
    popa
    iret

; Page faults push error, EIP, and CS. Ring-3 faults are recovered
; by terminating the current application; kernel faults remain fatal.
page_fault_stub:
    cli
    mov eax, [esp]
    mov edx, [esp + 4]
    mov ecx, [esp + 8]
    push dword [esp + 16]   ; user ESP from privilege-transition frame
    push ecx                 ; CS
    push edx                 ; EIP
    push eax                 ; error code
    call exec_user_page_fault
    add esp, 16              ; discard C arguments
    add esp, 4               ; discard CPU-pushed page-fault error code
    iretd
syscall_stub:
    cld
    pusha
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    lea esi, [esp + 16]      ; address of the PUSHA register frame
    mov ebp, esp
    and esp, 0xFFFFFFF0
    push dword [esi + 20]    ; arg3 (EDX)
    push dword [esi + 24]    ; arg2 (ECX)
    push dword [esi + 16]    ; arg1 (EBX)
    push dword [esi + 28]    ; syscall number (EAX)
    call syscall_dispatch
    add esp, 16
    mov esp, ebp
    cmp dword [esi + 28], SYS_EXIT
    jne .syscall_return
    cli
    mov ebp, esp
    and esp, 0xFFFFFFF0
    push eax
    call exec_user_exit
.syscall_return:
    mov [esi + 28], eax
    pop gs
    pop fs
    pop es
    pop ds
    popa
    iretd

; CPU exception stubs. Vectors whose hardware frame includes an error code
; do not synthesize one; all other vectors push a zero error code.
%macro ISR_NOERR 1
global isr%1_stub
isr%1_stub:
    push dword 0
    push dword %1
    jmp exception_common
%endmacro

%macro ISR_ERR 1
global isr%1_stub
isr%1_stub:
    push dword %1
    jmp exception_common
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

exception_common:
    cli
    cld
    pusha
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    lea esi, [esp + 48]      ; vector, error, EIP, CS
    mov ebp, esp
    and esp, 0xFFFFFFF0
    test dword [esi + 12], 3
    jz .kernel_exception_stack
    push dword [esi + 20]   ; user ESP from privilege-transition frame
    jmp .exception_args
.kernel_exception_stack:
    push dword 0            ; no user ESP on a ring-0 exception
.exception_args:
    push dword [esi + 12]   ; CS
    push dword [esi + 8]    ; EIP
    push dword [esi + 4]    ; error code
    push dword [esi]        ; vector
    call exec_user_exception
    ; A resolved user page fault returns here and retries the faulting op.
    mov esp, ebp
    pop gs
    pop fs
    pop es
    pop ds
    popa
    add esp, 8              ; discard vector and error code
    iretd

section .note.GNU-stack noalloc noexec nowrite progbits
