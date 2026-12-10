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
extern page_fault_handler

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

; Page faults push an error code. The handler is fatal until process-level
; fault recovery exists, so the stub only needs to establish kernel data
; segments and pass the error code to C.
page_fault_stub:
    cli
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov eax, [esp]
    push eax
    call page_fault_handler
.page_fault_halt:
    cli
    hlt
    jmp .page_fault_halt

syscall_stub:
    pusha
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov esi, esp
    push dword [esi + 20]
    push dword [esi + 24]
    push dword [esi + 16]
    push dword [esi + 28]
    call syscall_dispatch
    add esp, 16
    cmp dword [esi + 28], SYS_EXIT
    jne .syscall_return
    push eax
    call exec_app_exit
    add esp, 4
.syscall_return:
    mov [esi + 28], eax
    popa
    iretd

section .note.GNU-stack noalloc noexec nowrite progbits
