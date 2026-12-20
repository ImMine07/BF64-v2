/* BF64 v2.0 PM32 - Stage 2 Shared 16->32-bit Real Mode Check & PM32 Trampoline (512B @ 0000:7E00) */
.code16
.intel_syntax noprefix
.section .text
.global _start

.equ BOOTINFO_ADDR, 0x0500

_start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti

    /* Zero BootInfo (12 bytes @ 0x0500) and store boot drive */
    mov di, BOOTINFO_ADDR
    mov cx, 6
    rep stosw
    mov byte ptr [BOOTINFO_ADDR], dl

    /* Set 80x25 color text mode and hide BIOS cursor */
    mov ax, 0x0003
    int 0x10
    mov ah, 0x01
    mov cx, 0x2607
    int 0x10

    /* Print Real Mode Startup Header directly to VGA 0xB800 */
    mov ax, 0xB800
    mov es, ax
    xor di, di
    mov ah, 0x0F
    mov si, offset rm_hdr
    call rm_puts
    mov di, 160
    mov ax, 0x072D
    mov cx, 50
    rep stosw
    mov di, 320
    mov ah, 0x0E
    mov si, offset rm_sec
    call rm_puts

    /* [RM 1/3] BIOS Memory Probe (INT 12h + INT 15h E801h) */
    mov di, 480
    mov si, offset rm_m1
    call rm_line

    int 0x12
    mov word ptr [BOOTINFO_ADDR + 4], ax

    mov ax, 0xE801
    xor bx, bx
    xor cx, cx
    xor dx, dx
    int 0x15
    jc .no_e801
    test ax, ax
    jnz .e801_ok
    mov ax, cx
    mov bx, dx
.e801_ok:
    movzx eax, ax
    movzx ebx, bx
    shl ebx, 6
    add eax, ebx
    mov dword ptr [BOOTINFO_ADDR + 8], eax
.no_e801:
    call rm_print_ok

    /* [RM 2/3] A20 Address Gate Enable & Canonical Wrap Check */
    mov di, 640
    mov si, offset rm_m2
    call rm_line

    mov ax, 0x2401
    int 0x15
    in al, 0x92
    test al, 0x02
    jnz .a20_chk
    or al, 0x02
    and al, 0xFE
    out 0x92, al
.a20_chk:
    push es
    mov ax, 0xFFFF
    mov es, ax
    mov al, byte ptr ds:[0x0501]
    mov ah, byte ptr es:[0x0511]
    mov byte ptr ds:[0x0501], 0x00
    mov byte ptr es:[0x0511], 0xFF
    cmp byte ptr ds:[0x0501], 0xFF
    mov byte ptr es:[0x0511], ah
    mov byte ptr ds:[0x0501], al
    pop es
    je .a20_res
    inc byte ptr [BOOTINFO_ADDR + 1]
.a20_res:
    call rm_print_ok

    /* [RM 3/3] 4GB Flat GDT & CR0.PE Protected Mode Switch */
    mov di, 800
    mov si, offset rm_m3
    call rm_line
    call rm_print_ok

    /* Disable interrupts, load 4GB Flat GDT, set CR0.PE=1, far jump to 32-bit */
    cli
    lgdt [gdt_desc]

    mov eax, cr0
    or eax, 1
    mov cr0, eax

    .byte 0xEA
    .word pm32_entry, 0x0008

/* Print label DS:SI at row base DI and pad '.' to col 46 + ' ' (leaves DI at col 47) */
rm_line:
    mov ah, 0x07
    lea bx, [di + 92]
    call rm_puts
    mov al, ' '
    stosw
    mov al, '.'
.dot:
    cmp di, bx
    jae .dend
    stosw
    jmp .dot
.dend:
    mov al, ' '
    stosw
    ret

rm_print_ok:
    mov ah, 0x0A
    mov si, offset rm_ok
rm_puts:
    lodsb
    test al, al
    jz .rm_done
    stosw
    jmp rm_puts
.rm_done:
    ret

rm_hdr: .asciz "BF64 b2.2 (Build 2026.00017) System Startup"
rm_sec: .asciz "[Real Mode Check]"
rm_m1:  .asciz "[1/3] BIOS Memory (INT 12h/E801)"
rm_m2:  .asciz "[2/3] A20 Address Gate"
rm_m3:  .asciz "[3/3] Flat GDT & PM32 Switch"
rm_ok:  .asciz "[OK]"

.balign 8, 0
gdt_start:
    .quad 0x0000000000000000
    .word 0xFFFF, 0x0000
    .byte 0x00, 0x9A, 0xCF, 0x00
    .word 0xFFFF, 0x0000
    .byte 0x00, 0x92, 0xCF, 0x00
gdt_end:

gdt_desc:
    .word gdt_end - gdt_start - 1
    .long gdt_start

.code32
pm32_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x00090000

    push BOOTINFO_ADDR
    mov eax, 0x00010000
    call eax

.halt32:
    cli
    hlt
    jmp .halt32

.org 512
