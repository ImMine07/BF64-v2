/* BF64 v2.1 PM32 - Dual-Mode HDD MBR (512B @ 0000:7C00)
 *   - Pure Unified BFFS (LBA 1 == "BFFS"): walks 32-bit FAT linked list for BF64.SYS
 *     (first 512 B -> 0000:7E00 Stage 2, remainder -> 1000:0000 Kernel)
 *   - Legacy BF64FS (LBA 1 != "BFFS"): loads raw Stage 2 + 127-sector Kernel
 */
.code16
.intel_syntax noprefix
.section .text
.global _start

.equ KERNEL_SECTORS, 127
.equ SB_BUF,         0x0800     /* 512 B BFFS Superblock scratch copy */
.equ FAT_BUF,        0x0A00     /* 512 B FAT sector buffer */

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
    mov ebp, eax                    /* EBP = p1_lba */

    /* Read Partition 1 first sector -> 0000:7E00 */
    mov cx, 1
    mov bx, 0x7E00
    xor dx, dx
    call read_lba
    jc mbr_err

    /* Check if Partition 1 starts with BFFS Superblock ("BFFS" = 0x53464642) */
    cmp dword ptr [0x7E00], 0x53464642
    je boot_bffs

/* --- Legacy BF64FS Mode: 0000:7E00 already holds Stage 2 --- */
    lea eax, [ebp + 1]
    mov bx, 0x0000
    mov dx, 0x1000
    mov di, KERNEL_SECTORS
.kload:
    mov cx, di
    cmp cx, 16
    jbe .klast
    mov cx, 16
.klast:
    push eax
    call read_lba
    pop eax
    jc mbr_err
    movzx esi, cx
    add eax, esi
    sub di, cx
    jz .boot_jump
    shl cx, 9
    add bx, cx
    jmp .kload

/* --- Pure Unified BFFS Mode: walk FAT linked list from sys_first_cluster --- */
boot_bffs:
    /* Copy Superblock 0x7E00 -> SB_BUF (0x0800) so 0x7E00 is free for Stage 2 */
    mov si, 0x7E00
    mov di, SB_BUF
    mov cx, 256
    rep movsw

    mov ebp, [SB_BUF + 0x0C]        /* EBP = cur_cl (sys_first_cluster) */
    test ebp, ebp
    jz mbr_err
    mov di, 0x1000                  /* DI = k_seg (0x1000), first cluster flagged via SI=1 */
    mov si, 1

.cl_loop:
    test ebp, ebp
    jz .boot_jump
    cmp ebp, 0xFFFFFFFF
    je .boot_jump

    /* EAX = data_lba + (cur_cl - 1) * 8 */
    lea eax, [ebp - 1]
    shl eax, 3
    add eax, [SB_BUF + 0x24]        /* data_lba */

    test si, si
    jz .cl_kernel

    /* Cluster 0 of BF64.SYS: sector 0 -> 0000:7E00 (Stage 2), sectors 1..7 -> 1000:0000 */
    xor si, si
    push eax
    mov cx, 1
    mov bx, 0x7E00
    xor dx, dx
    call read_lba
    pop eax
    jc mbr_err

    inc eax
    mov cx, 7
    xor bx, bx
    mov dx, 0x1000
    call read_lba
    jc mbr_err
    jmp .next_cl

.cl_kernel:
    /* Subsequent 4 KB clusters -> DI:0x0E00, then DI += 0x0100 (4 KB) */
    mov cx, 8
    mov bx, 0x0E00
    mov dx, di
    call read_lba
    jc mbr_err
    add di, 0x0100

.next_cl:
    /* Next cluster = FAT[EBP]: sector = fat_lba + (EBP >> 7) */
    mov eax, ebp
    shr eax, 7
    add eax, [SB_BUF + 0x14]        /* fat_lba */
    mov cx, 1
    mov bx, FAT_BUF
    xor dx, dx
    call read_lba
    jc mbr_err

    mov bx, bp
    and bx, 127
    shl bx, 2
    mov ebp, [FAT_BUF + bx]
    jmp .cl_loop

.boot_jump:
    mov dl, [mbr_drive]
    .byte 0xEA
    .word 0x7E00, 0x0000

/* Read CX sectors from EAX (LBA) into DX:BX (preserves SI, DI, BP, BX, CX, DX) */
read_lba:
    mov word ptr [dap_cnt], cx
    mov word ptr [dap_off], bx
    mov word ptr [dap_seg], dx
    mov dword ptr [dap_lba], eax
    pushad
    mov cx, 3
.retry:
    mov word ptr [dap], 0x0010
    mov dword ptr [dap_lba + 4], 0
    mov ah, 0x42
    mov dl, [mbr_drive]
    mov si, offset dap
    int 0x13
    jnc .ok
    xor ah, ah
    mov dl, [mbr_drive]
    int 0x13
    loop .retry
    popad
    stc
    ret
.ok:
    popad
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

mbr_drive:  .byte 0x80
msg_err:    .asciz "Error loading OS"

.org 446
.fill 64, 1, 0
.word 0xAA55
