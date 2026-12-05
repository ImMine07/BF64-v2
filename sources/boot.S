/* BF64 v2.0 PM32 - Stage 1 Floppy Bootloader (512B, bf64exec compatible) */
.code16
.intel_syntax noprefix
.section .text
.global _start

.equ KERNEL_SECTORS, 127

_start:
    jmp short stage1
    nop
    .ascii "bf64exec"

stage1:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti

    mov [s1_drive], dl

    /* Query drive geometry (fallback 18 SPT / 2 Heads for 1.44MB) */
    mov ah, 0x08
    mov dl, [s1_drive]
    xor di, di
    mov es, di
    int 0x13
    jc geom_def
    and cx, 0x003F
    jz geom_def
    mov [s1_spt], cx
    xor ah, ah
    mov al, dh
    inc ax
    mov [s1_heads], ax

geom_def:
    /* 1) Load Stage 2 PM32 trampoline (LBA 1 -> 0000:7E00, 1 sector) */
    xor ax, ax
    mov es, ax
    mov ax, 1
    mov bx, 0x7E00
    mov cx, 1
    call read_lba_cnt
    jc load_err

    /* 2) Load 32-bit Kernel (LBA 2..128 -> 1000:0000 in track bursts) */
    mov ax, 0x1000
    mov es, ax
    mov word ptr [s1_lba], 2
    mov word ptr [s1_buf], 0x0000
    mov word ptr [s1_left], KERNEL_SECTORS

load_loop:
    mov ax, [s1_lba]
    mov bx, [s1_buf]
    mov cx, [s1_left]
    call read_lba_cnt
    jc load_err
    add [s1_lba], ax
    sub [s1_left], ax
    jz load_done
    shl ax, 9
    add [s1_buf], ax
    jmp load_loop

load_done:
    mov dl, [s1_drive]
    .byte 0xEA
    .word 0x7E00, 0x0000

/* Read up to CX sectors starting at LBA=AX into ES:BX (clamped to current track).
 * Returns: CF=0 and AX = sectors read, or CF=1 on failure. */
read_lba_cnt:
    push bp
    xor dx, dx
    div word ptr [s1_spt]       /* AX = track, DX = sec0 (0..spt-1) */
    mov si, [s1_spt]
    sub si, dx                  /* SI = sectors remaining on this track */
    cmp si, cx
    jbe .cnt_ok
    mov si, cx
.cnt_ok:
    mov cl, dl
    inc cl                      /* CL = 1-based sector */
    xor dx, dx
    div word ptr [s1_heads]     /* AX = cyl, DX = head */
    mov dh, dl
    mov ch, al
    shl ah, 6
    or cl, ah
    mov dl, [s1_drive]

    mov bp, 3
.retry:
    push cx
    push dx
    mov ax, si
    mov ah, 0x02
    int 0x13
    pop dx
    pop cx
    jnc .ok
    push dx
    xor ah, ah
    int 0x13
    pop dx
    dec bp
    jnz .retry
    pop bp
    stc
    ret
.ok:
    mov ax, si
    pop bp
    clc
    ret

load_err:
    mov si, offset s1_err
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

s1_drive: .byte 0
s1_spt:   .word 18
s1_heads: .word 2
s1_lba:   .word 2
s1_buf:   .word 0
s1_left:  .word KERNEL_SECTORS
s1_err:   .asciz "Disk read error. Press Ctrl+Alt+Del to restart."

.org 510
.word 0xAA55
