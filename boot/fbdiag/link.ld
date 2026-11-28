ENTRY(_start)

SECTIONS
{
    . = 0x80080000;     /* aboot's arm64 Image load address (base 0x80000000 + text_offset 0x80000) */

    .text : {
        *(.text.boot)
        *(.text .text.*)
    }

    .rodata : {
        *(.rodata .rodata.*)
    }

    .data : {
        *(.data .data.*)
    }

    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    }

    . = ALIGN(16);
    __loader_end = .;
}
