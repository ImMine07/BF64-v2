/* BF64 v2.0 PM32 - HDD MBR Template (512B @ 0000:7C00) */
.code16
.intel_syntax noprefix
.section .text
.global _start

.equ KERNEL_SECTORS, 127

_start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti

    mov [mbr_drive], dl
    mov eax, [0x7C00 + 0x1BE + 8]   /* Partition 1 start LBA (default 1) */
    mov [mbr_p1_lba], eax

    /* 1) Load Stage 2 (1 sector @ p1_lba -> 0000:7E00) */
    mov dword ptr [dap_lba], eax
    mov word ptr [dap_cnt], 1
    mov word ptr [dap_off], 0x7E00
    mov word ptr [dap_seg], 0x0000
    call mbr_lba_read
    jc mbr_err

    /* 2) Load 32-bit Kernel (127 sectors @ p1_lba+1 -> 1000:0000 in 16-sector bursts) */
    mov eax, [mbr_p1_lba]
    inc eax
    mov dword ptr [dap_lba], eax
    mov word ptr [dap_off], 0x0000
    mov word ptr [dap_seg], 0x1000
    mov bx, KERNEL_SECTORS
.kload:
    mov cx, bx
    cmp cx, 16
    jbe .klast
    mov cx, 16
.klast:
    mov word ptr [dap_cnt], cx
    push bx
    push cx
    call mbr_lba_read
    pop cx
    pop bx
    jc mbr_err
    movzx eax, cx
    add dword ptr [dap_lba], eax
    sub bx, cx
    jz .kdone
    shl cx, 9
    add word ptr [dap_off], cx
    jmp .kload
.kdone:

    mov dl, [mbr_drive]
    .byte 0xEA
    .word 0x7E00, 0x0000

mbr_lba_read:
    mov si, 3
.retry:
    mov word ptr [dap], 0x0010
    mov dword ptr [dap_lba + 4], 0
    mov ah, 0x42
    mov dl, [mbr_drive]
    push si
    mov si, offset dap
    int 0x13
    pop si
    jnc .ok
    xor ah, ah
    mov dl, [mbr_drive]
    int 0x13
    dec si
    jnz .retry
    stc
    ret
.ok:
    clc
    ret

mbr_err:
    mov si, offset msg_err
.el:
    lodsb
    test al, al
    jz .halt
    mov ah, 0x0E
    int 0x10
    jmp .el
.halt:
    cli
    hlt
    jmp .halt

.balign 4, 0
dap:     .byte 0x10, 0x00
dap_cnt: .word 1
dap_off: .word 0x7E00
dap_seg: .word 0x0000
dap_lba: .long 1, 0

mbr_p1_lba: .long 1
mbr_drive:  .byte 0x80
msg_err:    .asciz "Error loading operating system"

.org 446
.fill 64, 1, 0
.word 0xAA55
