# EE-only handoff, linked at 0x01EF0000 (kseg0 alias 0x81EF0000).
#
# Entry points:
#   0x01EF0000 (_start)              - User-mode entry reached via eret from kernel_syscall_hook
#   0x81EF0020 (kernel_syscall_hook) - Kernel-mode syscall trampoline (EXL=1)
#
# Metadata written by stage2_trampoline.S at 0x01F00100 (accessed via kseg1 0xA1F00100):
#   +0x00 (0x01F00100): sct_kseg0 (0x80000000 | sct_phys)
#   +0x10 (0x01F00110): orig slice 0 (syscalls 0x04..0x07, 4 words)
#   +0x20 (0x01F00120): orig slice 1 (syscalls 0x14..0x17, 4 words)
#   +0x30 (0x01F00130): orig slice 2 (syscalls 0x28..0x2B, 4 words)
#   +0x40 (0x01F00140): orig slice 3 (syscalls 0x4C..0x4F, 4 words)
#   +0x50 (0x01F00150): orig slice 4 (syscalls 0x64..0x67, 4 words)
#   +0x84 (0x01F00184): argc (1), argv_ptr (0x01F00190), 0, "mc0:/BOOT/BOOT.ELF\0"
#
# Release struct written by boot.irx at 0x21F001C0 (48 bytes):
#   +0x00: entry, +0x04: checksum, +0x08: source, +0x0C: checksum_bytes,
#   +0x10: tail_addr, +0x14: tail_bytes, +0x18..+0x27: tail[16],
#   +0x28: source_end, +0x2C: final_dest

.set noreorder
.set noat
.text
.globl _start
_start:
    b user_entry
    nop

.org 0x20
kernel_syscall_hook:
    # Kernel-mode syscall hook (called with EXL=1 via ROM0:KERNEL SyscallTable).
    # $sp+8 holds the saved user/kernel return EPC.
    # If EPC >= 0x80000000 (ISR/kernel calling iSignalSema etc.), pass through.
    lw $t0, 8($sp)
    nop
    bltz $t0, isr_passthrough
    nop

    # First user-mode syscall: restore all 5 SyscallTable slices via kseg0.
    lui $t2, 0xa1f0
    lw $t3, 0x100($t2)          # $t3 = sct_kseg0
    nop
    lw $t4, 0x110($t2); lw $t5, 0x114($t2); lw $t6, 0x118($t2); lw $t7, 0x11c($t2)
    sw $t4, 0x010($t3); sw $t5, 0x014($t3); sw $t6, 0x018($t3); sw $t7, 0x01c($t3)
    lw $t4, 0x120($t2); lw $t5, 0x124($t2); lw $t6, 0x128($t2); lw $t7, 0x12c($t2)
    sw $t4, 0x050($t3); sw $t5, 0x054($t3); sw $t6, 0x058($t3); sw $t7, 0x05c($t3)
    lw $t4, 0x130($t2); lw $t5, 0x134($t2); lw $t6, 0x138($t2); lw $t7, 0x13c($t2)
    sw $t4, 0x0a0($t3); sw $t5, 0x0a4($t3); sw $t6, 0x0a8($t3); sw $t7, 0x0ac($t3)
    lw $t4, 0x140($t2); lw $t5, 0x144($t2); lw $t6, 0x148($t2); lw $t7, 0x14c($t2)
    sw $t4, 0x130($t3); sw $t5, 0x134($t3); sw $t6, 0x138($t3); sw $t7, 0x13c($t3)
    lw $t4, 0x150($t2); lw $t5, 0x154($t2); lw $t6, 0x158($t2); lw $t7, 0x15c($t2)
    sw $t4, 0x190($t3); sw $t5, 0x194($t3); sw $t6, 0x198($t3); sw $t7, 0x19c($t3)

    # Redirect kernel epilogue eret to user_entry (0x01EF0000).
    lui $t0, 0x01ef
    sw $t0, 8($sp)
    sync.l
    jr $ra
    move $v0, $zero

isr_passthrough:
    # Dispatch original syscall handler saved at 0xA1F00110..0xA1F0015F.
    lui $t2, 0xa1f0
    andi $t1, $v1, 3
    sll $t1, $t1, 2
    srl $t3, $v1, 2
    li $t4, 0x01
    beq $t3, $t4, p_s0
    li $t4, 0x05
    beq $t3, $t4, p_s1
    li $t4, 0x0a
    beq $t3, $t4, p_s2
    li $t4, 0x13
    beq $t3, $t4, p_s3
    nop
    # slice 4 (0x64..0x67)
    addu $t2, $t2, $t1
    lw $t5, 0x150($t2)
    nop
    jr $t5
    nop
p_s0:
    addu $t2, $t2, $t1
    lw $t5, 0x110($t2)
    nop
    jr $t5
    nop
p_s1:
    addu $t2, $t2, $t1
    lw $t5, 0x120($t2)
    nop
    jr $t5
    nop
p_s2:
    addu $t2, $t2, $t1
    lw $t5, 0x130($t2)
    nop
    jr $t5
    nop
p_s3:
    addu $t2, $t2, $t1
    lw $t5, 0x140($t2)
    nop
    jr $t5
    nop

user_entry:
    li $v1, 0x2f                # GetThreadId
    syscall
    nop
    move $a0, $v0
    move $a1, $zero
    li $v1, 0x29                # ChangeThreadPriority(self, 0)
    syscall
    nop
    li $s4, 0x15                # DisableIntc(0..3)
    bal intc_channels
    nop
    move $a0, $zero
    li $v1, 0x64                # FlushCache(0)
    syscall
    nop
    lui $t4, 0x1000
    ori $t4, $t4, 0xf220        # SIF MSFLAG (0x1000F220), SMFLAG at +16 (0x1000F230)
    li $t5, 0x8000
    sw $t5, 16($t4)             # Clear stale SMFLAG bit 15
    lui $t5, 0x1000             # Publish EE_PAYLOAD_BEACON_BIT (0x10000000)
    sw $t5, 0($t4)
    lw $t5, 0($t4)
    lui $sp, 0x01ff

wait_release:
    lw $t5, 16($t4)
    andi $t5, $t5, 0x8000
    beqz $t5, wait_release
    nop
    sw $t5, 16($t4)             # Ack SMFLAG bit 15

    bal install_tail
    nop
    bnez $v0, halt
    nop

    lui $t4, 0x21f0
    lw $s0, 0x1c8($t4)          # source
    lw $s1, 0x1cc($t4)          # checksum_bytes
    lui $t6, 0x2000
    or $s0, $s0, $t6
    move $a0, $s0
    bal checksum
    nop
    beqz $v0, halt
    nop

    bal validate_copy
    nop
    bnez $v0, halt
    nop

    # Copy "mc0:/BOOT/BOOT.ELF" argv to 0x00088000 (below 1 MiB)
    lui $t0, 0x0008
    ori $t0, $t0, 0x8000
    li $t1, 1
    sw $t1, 0($t0)              # argc = 1
    addiu $t1, $t0, 68
    sw $t1, 4($t0)              # argv[0] = 0x00088044
    sw $zero, 8($t0)            # argv[1] = NULL
    lui $t2, 0x01f0
    ori $t2, $t2, 0x0190
    li $t3, 20
arg_copy:
    lbu $t5, 0($t2)
    addiu $t2, $t2, 1
    sb $t5, 0($t1)
    addiu $t3, $t3, -1
    bnez $t3, arg_copy
    addiu $t1, $t1, 1

    move $a0, $zero
    li $v1, 0x64                # FlushCache(0)
    syscall
    nop
    li $a0, 2
    li $v1, 0x64                # FlushCache(2)
    syscall
    nop

    la $a0, sdk_entry
    move $a1, $zero
    move $a2, $zero
    move $a3, $zero
    li $v1, 7                   # ExecPS2(sdk_entry, 0, 0, 0)
    syscall
    nop

halt:
    b halt
    nop

sdk_entry:
    # SetupThread with 16 KiB scratchpad stack and VU1 data-memory heap
    move $a0, $zero
    lui $a1, 0x7000
    li $a2, 0x4000
    lui $a3, 0x01f0
    ori $a3, $a3, 0x0200
    la $t0, sdk_exit
    move $gp, $zero
    li $v1, 60                  # SetupThread
    syscall
    nop
    move $sp, $v0

    lui $a0, 0x1100
    ori $a0, $a0, 0xc000
    li $a1, 0x4000
    li $v1, 61                  # SetupHeap
    syscall
    nop

    # Copy pure-assembly loader stub to 0x00084000
    la $t0, mini_loader
    lui $t1, 0x0008
    ori $t1, $t1, 0x4000
    li $t2, 24
copy_loader:
    lw $t3, 0($t0)
    addiu $t0, $t0, 4
    sw $t3, 0($t1)
    addiu $t2, $t2, -1
    bnez $t2, copy_loader
    addiu $t1, $t1, 4

    move $a0, $zero
    li $v1, 0x64
    syscall
    nop
    li $a0, 2
    li $v1, 0x64
    syscall
    nop
    lui $t9, 0x0008
    ori $t9, $t9, 0x4000
    jr $t9
    nop

sdk_exit:
    li $v1, 35                  # ExitThread
    syscall
    nop
    b halt
    nop

# Pure-assembly minimal loader copied to 0x00084000 (safe from ELF overwrite).
    .balign 4
mini_loader:
    lui $t4, 0x21f0
    lw $t1, 0x1ec($t4)          # final_dest (0 if already loaded directly)
    beqz $t1, ml_exec
    nop
    lw $t0, 0x1c8($t4)          # source
    lui $t2, 0x2000
    or $t0, $t0, $t2            # uncached source alias after IOP DMA
    lw $t2, 0x1cc($t4)          # size in bytes
    nop
ml_copy:
    beqz $t2, ml_exec
    lbu $t3, 0($t0)
    addiu $t0, $t0, 1
    sb $t3, 0($t1)
    addiu $t2, $t2, -1
    b ml_copy
    addiu $t1, $t1, 1
ml_exec:
    move $a0, $zero
    li $v1, 0x64                # FlushCache(0)
    syscall
    nop
    li $a0, 2
    li $v1, 0x64                # FlushCache(2)
    syscall
    nop
    lui $t4, 0x21f0
    lw $a0, 0x1c0($t4)          # entry point
    move $a1, $zero             # gp = 0
    li $a2, 1                   # argc = 1
    lui $a3, 0x0008
    ori $a3, $a3, 0x8004        # argv = &("mc0:/BOOT/BOOT.ELF")
    li $v1, 7                   # ExecPS2
    syscall
    nop
ml_hang:
    b ml_hang
    nop
    .balign 4
mini_loader_end:

install_tail:
    lui $t4, 0x21f0
    lw $t0, 0x1d4($t4)
    beqz $t0, tail_ok
    sltiu $t1, $t0, 16
    beqz $t1, tail_bad
    nop
    lw $t2, 0x1d0($t4)
    nop
    lw $t1, 0x1e8($t4)
    addu $t3, $t2, $t0
    bne $t1, $t3, tail_bad
    nop
    lw $t1, 0x1c8($t4)
    nop
    sltu $t3, $t2, $t1
    bnez $t3, tail_bad
    nop
    andi $t1, $t2, 15
    bnez $t1, tail_bad
    lui $t1, 0x0100
    sltu $t3, $t2, $t1
    bnez $t3, tail_bad
    lui $t1, 0x01ef
    sltu $t3, $t2, $t1
    beqz $t3, tail_bad
    subu $t1, $t1, $t2
    sltu $t1, $t1, $t0
    bnez $t1, tail_bad
    nop
    lui $t1, 0x2000
    or $t2, $t2, $t1
    addiu $t1, $t4, 0x1d8
tail_loop:
    lbu $t3, 0($t1)
    addiu $t1, $t1, 1
    sb $t3, 0($t2)
    addiu $t0, $t0, -1
    bnez $t0, tail_loop
    addiu $t2, $t2, 1
tail_ok:
    jr $ra
    move $v0, $zero
tail_bad:
    jr $ra
    li $v0, -1

validate_copy:
    lui $t4, 0x21f0
    lw $t1, 0x1ec($t4)
    beqz $t1, validate_done
    lw $t0, 0x1c8($t4)
    lw $t2, 0x1cc($t4)
    nop
    beqz $t2, copy_bad
    andi $t5, $t0, 15
    bnez $t5, copy_bad
    lui $t4, 0x0100
    sltu $t5, $t0, $t4
    bnez $t5, copy_bad
    lui $t4, 0x0010
    sltu $t5, $t1, $t4
    bnez $t5, copy_bad
    lui $t4, 0x01ef
    sltu $t5, $t0, $t4
    beqz $t5, copy_bad
    subu $t5, $t4, $t0
    sltu $t5, $t5, $t2
    bnez $t5, copy_bad
    nop
    sltu $t5, $t1, $t4
    beqz $t5, copy_bad
    subu $t5, $t4, $t1
    sltu $t5, $t5, $t2
    bnez $t5, copy_bad
    nop
    addu $t3, $t0, $t2
    addu $t6, $t1, $t2
    lui $t4, 0x21f0
    lw $t5, 0x1e8($t4)
    nop
    bne $t5, $t3, copy_bad
    nop
    lw $t7, 0x1c0($t4)
    nop
    andi $t5, $t7, 3
    bnez $t5, copy_bad
    nop
    sltu $t5, $t7, $t1
    bnez $t5, copy_bad
    nop
    sltu $t5, $t7, $t6
    beqz $t5, copy_bad
    nop
    sltu $t5, $t1, $t3
    beqz $t5, validate_done
    nop
    sltu $t5, $t0, $t6
    bnez $t5, copy_bad
    nop
validate_done:
    jr $ra
    move $v0, $zero
copy_bad:
    jr $ra
    li $v0, -1

checksum:
    lui $t4, 0x21f0
    lw $t0, 0x1c4($t4)
    move $t1, $a0
    srl $t2, $s1, 2
    sll $t2, $t2, 2
    addu $t2, $t1, $t2
    move $t3, $zero
    beq $t1, $t2, checksum_bytes
    andi $t6, $s1, 3
checksum_words:
    lw $t5, 0($t1)
    addiu $t1, $t1, 4
    bne $t1, $t2, checksum_words
    addu $t3, $t3, $t5
checksum_bytes:
    beqz $t6, checksum_compare
    move $t7, $zero
checksum_byte_loop:
    lbu $t5, 0($t1)
    addiu $t1, $t1, 1
    sllv $t5, $t5, $t7
    addu $t3, $t3, $t5
    addiu $t6, $t6, -1
    bnez $t6, checksum_byte_loop
    addiu $t7, $t7, 8
checksum_compare:
    move $v0, $zero
    bne $t3, $t0, checksum_done
    nop
    li $v0, 1
checksum_done:
    jr $ra
    nop

intc_channels:
    li $s6, 3
intc_loop:
    move $a0, $s6
    move $v1, $s4
    syscall
    nop
    addiu $s6, $s6, -1
    bgez $s6, intc_loop
    nop
    jr $ra
    nop
    .balign 16
