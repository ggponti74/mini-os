#include "idt.h"

#define IDT_ENTRIES 256

struct idt_entry idt[IDT_ENTRIES];
struct idt_ptr idtp;

// Assembly routine defined in kernel/interrupts.asm or kernel/boot.asm
extern void idt_load(uint32_t idt_ptr_addr);
extern void isr_default_stub(void);
extern void irq0_timer_stub(void);
extern void irq1_keyboard_stub(void); // Declared here
extern void syscall_stub(void);
extern void isr0_stub(void);\nextern void isr1_stub(void);\nextern void isr2_stub(void);\nextern void isr3_stub(void);\nextern void isr4_stub(void);\nextern void isr5_stub(void);\nextern void isr6_stub(void);\nextern void isr7_stub(void);\nextern void isr8_stub(void);\nextern void isr9_stub(void);\nextern void isr10_stub(void);\nextern void isr11_stub(void);\nextern void isr12_stub(void);\nextern void isr13_stub(void);\nextern void isr14_stub(void);\nextern void isr15_stub(void);\nextern void isr16_stub(void);\nextern void isr17_stub(void);\nextern void isr18_stub(void);\nextern void isr19_stub(void);\nextern void isr20_stub(void);\nextern void isr21_stub(void);\nextern void isr22_stub(void);\nextern void isr23_stub(void);\nextern void isr24_stub(void);\nextern void isr25_stub(void);\nextern void isr26_stub(void);\nextern void isr27_stub(void);\nextern void isr28_stub(void);\nextern void isr29_stub(void);\nextern void isr30_stub(void);\nextern void isr31_stub(void);

void idt_set_gate(uint8_t num, uint32_t base, uint16_t sel, uint8_t flags) {
    idt[num].base_low  = (base & 0xFFFF);
    idt[num].base_high = (base >> 16) & 0xFFFF;
    idt[num].sel       = sel;
    idt[num].always0   = 0;
    idt[num].flags     = flags;
}

void idt_init(void) {
    idtp.limit = (sizeof(struct idt_entry) * IDT_ENTRIES) - 1;
    idtp.base  = (uint32_t)&idt;

    // 1. Fallback for all 256 gates
    for (int i = 0; i < IDT_ENTRIES; i++) {
        idt_set_gate(i, (uint32_t)isr_default_stub, 0x08, 0x8E);
    }

    // 2. Map IRQ0 and IRQ1 to their handlers.
    idt_set_gate(32, (uint32_t)irq0_timer_stub, 0x08, 0x8E);
    idt_set_gate(33, (uint32_t)irq1_keyboard_stub, 0x08, 0x8E);
    idt_set_gate(0, (uint32_t)isr0_stub, 0x08, 0x8E);\n    idt_set_gate(1, (uint32_t)isr1_stub, 0x08, 0x8E);\n    idt_set_gate(2, (uint32_t)isr2_stub, 0x08, 0x8E);\n    idt_set_gate(3, (uint32_t)isr3_stub, 0x08, 0x8E);\n    idt_set_gate(4, (uint32_t)isr4_stub, 0x08, 0x8E);\n    idt_set_gate(5, (uint32_t)isr5_stub, 0x08, 0x8E);\n    idt_set_gate(6, (uint32_t)isr6_stub, 0x08, 0x8E);\n    idt_set_gate(7, (uint32_t)isr7_stub, 0x08, 0x8E);\n    idt_set_gate(8, (uint32_t)isr8_stub, 0x08, 0x8E);\n    idt_set_gate(9, (uint32_t)isr9_stub, 0x08, 0x8E);\n    idt_set_gate(10, (uint32_t)isr10_stub, 0x08, 0x8E);\n    idt_set_gate(11, (uint32_t)isr11_stub, 0x08, 0x8E);\n    idt_set_gate(12, (uint32_t)isr12_stub, 0x08, 0x8E);\n    idt_set_gate(13, (uint32_t)isr13_stub, 0x08, 0x8E);\n    idt_set_gate(14, (uint32_t)isr14_stub, 0x08, 0x8E);\n    idt_set_gate(15, (uint32_t)isr15_stub, 0x08, 0x8E);\n    idt_set_gate(16, (uint32_t)isr16_stub, 0x08, 0x8E);\n    idt_set_gate(17, (uint32_t)isr17_stub, 0x08, 0x8E);\n    idt_set_gate(18, (uint32_t)isr18_stub, 0x08, 0x8E);\n    idt_set_gate(19, (uint32_t)isr19_stub, 0x08, 0x8E);\n    idt_set_gate(20, (uint32_t)isr20_stub, 0x08, 0x8E);\n    idt_set_gate(21, (uint32_t)isr21_stub, 0x08, 0x8E);\n    idt_set_gate(22, (uint32_t)isr22_stub, 0x08, 0x8E);\n    idt_set_gate(23, (uint32_t)isr23_stub, 0x08, 0x8E);\n    idt_set_gate(24, (uint32_t)isr24_stub, 0x08, 0x8E);\n    idt_set_gate(25, (uint32_t)isr25_stub, 0x08, 0x8E);\n    idt_set_gate(26, (uint32_t)isr26_stub, 0x08, 0x8E);\n    idt_set_gate(27, (uint32_t)isr27_stub, 0x08, 0x8E);\n    idt_set_gate(28, (uint32_t)isr28_stub, 0x08, 0x8E);\n    idt_set_gate(29, (uint32_t)isr29_stub, 0x08, 0x8E);\n    idt_set_gate(30, (uint32_t)isr30_stub, 0x08, 0x8E);\n    idt_set_gate(31, (uint32_t)isr31_stub, 0x08, 0x8E);
    idt_set_gate(0x80, (uint32_t)syscall_stub, 0x08, 0xEF);

    // 3. Load IDT
    idt_load((uint32_t)&idtp);
}
