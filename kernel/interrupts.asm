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
extern exec_user_page_fault

; Load IDT table into CPU IDTR
idt_load:
    mov eax, [esp + 4]
    lidt [eax]
    ret

; Fallback handler for unhandled interrupts
isr_default_stub:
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
    pusha
    push ds
    push es
    push fs
    push gs

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    call hal_timer_irq_handler

    pop gs
    pop fs
    pop es
    pop ds
    popa
    iret

; IRQ1 Keyboard interrupt handler stub
irq1_keyboard_stub:
    pusha
    push ds
    push es
    push fs
    push gs

    mov ax, 0x10
    mov ds, ax
    mov es, ax

    call keyboard_handler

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
    push ecx
    push edx
    push eax
    call exec_user_page_fault
.page_fault_halt:
    cli
    hlt
    jmp .page_fault_halt
syscall_stub:
    pusha
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    lea esi, [esp + 16]      ; address of the PUSHA register frame
    push dword [esi + 20]    ; arg2 (EDX)
    push dword [esi + 24]    ; arg1 (ECX)
    push dword [esi + 16]    ; arg3 (EBX)
    push dword [esi + 28]    ; syscall number (EAX)
    call syscall_dispatch
    add esp, 16
    cmp dword [esi + 28], SYS_EXIT
    jne .syscall_return
    push eax
    call exec_user_exit
    add esp, 4
.syscall_return:
    mov [esi + 28], eax
    pop gs
    pop fs
    pop es
    pop ds
    popa
    iretd

section .note.GNU-stack noalloc noexec nowrite progbits
