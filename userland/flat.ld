ENTRY(_start)

/* Flat application image v1: a 20-byte header followed by page-separated
 * text, read-only data, and writable data/BSS. The loader validates offsets
 * before mapping the image into a Ring-3 address space.
 */
SECTIONS
{
    . = 0;
    .app_header : {
        LONG(0x4D4F5341) /* APP_IMAGE_MAGIC */
        LONG(_start)
        LONG(__text_end)
        LONG(__rodata_end)
        LONG(__image_end)
    }

    . = 0x1000;
    .text : {
        KEEP(*(.text.start))
        *(.text*)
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
    }
    .bss : {
        *(COMMON)
        *(.bss*)
    }
    . = ALIGN(0x1000);
    __image_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame*)
        *(.note*)
    }
}
