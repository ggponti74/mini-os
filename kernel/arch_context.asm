[bits 32]
global arch_context_switch
global arch_context_entry_trampoline
extern arch_context_returned

; cdecl: arch_context_switch(&old_esp, new_esp)
arch_context_switch:
    pushfd
    push ebp
    push ebx
    push esi
    push edi
    mov eax, [esp + 24]
    mov edx, [esp + 28]
    mov [eax], esp
    mov esp, edx
    pop edi
    pop esi
    pop ebx
    pop ebp
    popfd
    ret

; Synthetic initial frame: return address, entry function, argument.
arch_context_entry_trampoline:
    pop eax
    pop edx
    and esp, 0xFFFFFFF0
    sub esp, 12
    push edx
    call eax
    add esp, 16
    call arch_context_returned
.hang:
    cli
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
