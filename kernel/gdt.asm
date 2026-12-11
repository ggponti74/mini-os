[bits 32]
global gdt_load

; void gdt_load(const gdt_pointer_t *pointer)
gdt_load:
    mov eax, [esp + 4]
    lgdt [eax]

    ; Reload CS through a far jump, then reload every data segment.
    jmp 0x08:.reload_segments
.reload_segments:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
