OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)

SECTIONS
{
    . = 0x00400000;
    .app_header : {
        LONG(0x4D4F5341)
        LONG(_start - 0x00400000)
        LONG(__text_end - 0x00400000)
        LONG(__rodata_end - 0x00400000)
        LONG(__image_end - 0x00400000)
    }

    . = 0x00401000;
    .text : {
        KEEP(*(.text.start))
        *(.text*)
        *(.init)
        *(.fini)
    }
    . = ALIGN(0x1000);
    __text_end = .;

    .rodata : {
        *(.rodata*)
    }
    . = ALIGN(0x1000);
    __rodata_end = .;

    .data : {
        *(.data*)
        *(.got*)
        *(.sdata*)
        *(.ctors*)
        *(.dtors*)
        *(.init_array*)
        *(.fini_array*)
    }
    __app_file_end = .;

    __bss_start = .;
    .bss (NOLOAD) : {
        *(COMMON)
        *(.bss*)
        *(.sbss*)
    }
    __bss_end = .;

    . = ALIGN(0x1000);
    __image_end = .;
    _end = .;
    end = .;

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame*)
        *(.note*)
    }
}

ASSERT(__app_file_end <= 0x00500000,
       "BusyBox initialized image exceeds mini-os 1 MiB file limit")
ASSERT(__image_end <= 0x00500000,
       "BusyBox memory image exceeds mini-os 1 MiB application limit")
