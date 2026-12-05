OUTPUT_FORMAT(elf32-i386)
ENTRY(pak_init)

SECTIONS {
    . = 0x00058000;
    .header : { *(.header) }
    .text   : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    .bss    : {
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        __bss_end = .;
    }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
