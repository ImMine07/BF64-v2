/* BF64 v2.0 PM32 - 32-bit Kernel Entry Stub (.text.entry @ 0x00010000) */
.code32
.intel_syntax noprefix
.section .text.entry
.global _start
.extern kernel_main
.extern __bss_start
.extern __bss_end

_start:
    /* Stack top has: [esp] = return addr from stage2, [esp+4] = BootInfo* */
    mov esi, [esp + 4]

    /* Zero .bss cleanly */
    mov edi, offset __bss_start
    mov ecx, offset __bss_end
    sub ecx, edi
    xor eax, eax
    cld
    rep stosb

    /* Call C kernel_main(BootInfo *bi) */
    push esi
    call kernel_main
    add esp, 4

.halt:
    cli
    hlt
    jmp .halt
