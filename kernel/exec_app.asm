[bits 32]
global exec_app_call
global exec_app_exit

; Enter the application through an iret privilege transition. The C caller's
; stack and callee-saved registers remain suspended for the exit path.
exec_app_call:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi

    mov [app_exit_stack], esp
    pushfd
    pop eax
    mov [app_exit_eflags], eax
    cli

    mov eax, [ebp + 8]       ; entry point
    mov ebx, [ebp + 20]      ; initial user ESP

    ; Construct the privilege-return frame: SS, ESP, EFLAGS, CS, EIP.
    push dword 0x23
    push ebx
    push dword 0x202
    push dword 0x1B
    push eax

    ; User data selectors must be loaded before iret.
    mov ax, 0x23
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    iretd

; Called from a ring-0 handler on the dedicated TSS stack. Restore the
; suspended kernel caller and its original interrupt-enable state.
exec_app_exit:
    mov ecx, [esp + 4]
    mov edx, [app_exit_stack]
    test edx, edx
    jz .return_status

    mov dword [app_exit_stack], 0
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov esp, edx
    pop edi
    pop esi
    pop ebx
    pop ebp
    mov eax, ecx
    push dword [app_exit_eflags]
    popfd
    ret

.return_status:
    ret

section .bss
align 4
app_exit_stack:  resd 1
app_exit_eflags: resd 1

section .note.GNU-stack noalloc noexec nowrite progbits
