ENTRY(_start)

SECTIONS
{
    . = 0x00010000;

    .text : ALIGN(16) {
        KEEP(*(.text.entry))
        KEEP(*(.rodata.bf64_ver))
        *(.text*)
    }

    .rodata : ALIGN(16) {
        *(.rodata*)
    }

    .data : ALIGN(16) {
        *(.data*)
    }

    __bss_start = .;
    .bss : ALIGN(16) {
        *(COMMON)
        *(.bss*)
    }
    __bss_end = .;

    /DISCARD/ : {
        *(.eh_frame*)
        *(.comment*)
        *(.note*)
    }
}
