OUTPUT_FORMAT(elf32-i386)
ENTRY(app_main)

SECTIONS {
    . = 0x00068000;
    .entry  : { *(.entry) }
    .text   : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    . = ALIGN(512);
    .bss    : {
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        __bss_end = .;
    }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
