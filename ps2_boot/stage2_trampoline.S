.set noreorder
.set noat
.text
.globl _start

_start:
    # RUNNING IN ALLOCATED RAM AT $s0 IN UNCACHED SEGMENT (0xA0000000 | $s0)
    # Inputs: $s0 = buffer, $s4 = RAW_READER, $sp = stack (0x60c($sp) = active desc)

    # 1. READ BOOT.IRX (IRX_PAGES pages: 59490..) into $s0 + 0x800
    li $s7,59490
    addiu $s3,$s0,0x800
read_irx_loop:
    move $a0,$zero
    move $a1,$zero
    move $a2,$s7
    jalr $s4
    move $a3,$s3
    bnez $v0,fail_stop
    nop
    addiu $s7,$s7,1
    addiu $s3,$s3,512
    li $t0,59490 + IRX_PAGES
    bne $s7,$t0,read_irx_loop
    nop

    # 2. READ RESTORE PAGES 59540 & 59541 into $s0 + 0x4c00
    li $s7,59540
    addiu $s3,$s0,0x4c00
read_restore_loop:
    move $a0,$zero
    move $a1,$zero
    move $a2,$s7
    jalr $s4
    move $a3,$s3
    bnez $v0,fail_stop
    nop
    addiu $s7,$s7,1
    addiu $s3,$s3,512
    li $t0,59542
    bne $s7,$t0,read_restore_loop
    nop

    # 3. RESTORE sysclib memcpy (1024 bytes) at 0x8FE0
    addiu $t0,$s0,0x4c00
    ori $t1,$zero,0x8fe0
    li $t2,256
restore_memcpy_loop:
    lw $t3,0($t0)
    addiu $t0,$t0,4
    sw $t3,0($t1)
    addiu $t2,$t2,-1
    bnez $t2,restore_memcpy_loop
    addiu $t1,$t1,4

    # 4. DYNAMICALLY LOCATE mcman_initcache (0x2409ffff, 0x24080023)
    #    and decode DESCRIPTORS ($s5) and BUFFERS ($s6).
    move $t0,$s4
    lui $t1,1
    addu $t1,$t0,$t1       # scan up to $s4 + 0x10000
    li $t2,0x2409ffff      # li $t1, -1
    li $t3,0x24080023      # li $t0, 35
find_initcache:
    lw $t4,0($t0)
    lw $t5,4($t0)
    bne $t4,$t2,next_initcache
    nop
    beq $t5,$t3,found_initcache
    nop
next_initcache:
    addiu $t0,$t0,4
    bne $t0,$t1,find_initcache
    nop
    b fail_stop
    nop
found_initcache:
    lw $t4,8($t0)          # lui $a3, hi(DESC)
    lh $t5,12($t0)         # addiu $a3, $a3, lo(DESC)
    sll $t4,$t4,16
    addu $s5,$t4,$t5       # $s5 = DESCRIPTORS
    lw $t4,16($t0)         # lui $a2, hi(BUF)
    lh $t5,20($t0)         # addiu $a2, $a2, lo(BUF)
    sll $t4,$t4,16
    addu $s6,$t4,$t5       # $s6 = BUFFERS

    # Restore current cluster in its real cache buffer before fixing descriptors.
    lw $t7,0x60c($sp)
    nop
    subu $t0,$t7,$s5
    sll $t0,$t0,6
    addu $t0,$t0,$s6
    addiu $t1,$sp,0x20
    li $t2,256
copy_cluster:
    lw $t3,0($t1)
    addiu $t1,$t1,4
    sw $t3,0($t0)
    addiu $t2,$t2,-1
    bnez $t2,copy_cluster
    addiu $t0,$t0,4

    # 5. RESTORE MCMAN DESCRIPTOR TABLE (36 entries)
    move $t0,$s5
    move $t1,$s6
    lw $t7,0x60c($sp)
    li $t2,36
fix_descriptor_loop:
    sw $t1,4($t0)
    beq $t0,$t7,next_desc
    nop
    li $t3,-1
    sw $t3,0($t0)
    sw $zero,8($t0)
    sw $zero,12($t0)
next_desc:
    addiu $t0,$t0,16
    addiu $t1,$t1,1024
    addiu $t2,$t2,-1
    bnez $t2,fix_descriptor_loop
    nop

    # 6. FIND LOADCORE -> GetLibraryEntryTable() (head of live iop_library_t list)
    li $t0,0x0800
    li $t1,0x8000
    lui $t2,0x41c0
    lui $t3,0x616f         # "load" -> 0x64616f6c
    ori $t3,$t3,0x646c
    lui $t4,0x6f63         # "core" -> 0x65726f63
    ori $t4,$t4,0x6572
    # Note little-endian exact words:
    li $t3,0x64616f6c
    li $t4,0x65726f63
find_loadcore:
    lw $t5,0($t0)
    lw $t6,12($t0)
    bne $t5,$t2,next_loadcore
    nop
    bne $t6,$t3,next_loadcore
    nop
    lw $t6,16($t0)
    nop
    beq $t6,$t4,found_loadcore
    nop
next_loadcore:
    addiu $t0,$t0,4
    bne $t0,$t1,find_loadcore
    nop
    b fail_stop
    nop
found_loadcore:
    move $s2,$t0           # $s2 = loadcore export table (fallback for FlushIcache)
    lw $t9,32($t0)         # GetLibraryEntryTable (ordinal 3: 20 + 3*4 = 32)
    nop
    jalr $t9
    nop
    move $s3,$v0           # $s3 = head of live iop_library_t list

    # Resolve FlushIcache (loadcore #4)
    lw $s1,36($s2)         # save FlushIcache directly into $s1

    # Helper macro to resolve export ($a0=name_lo, $a1=name_hi, $a2=ordinal) -> $v0
    # Resolve sifman #7 (sceSifSetDma), #8 (sceSifDmaStat), #22 (sceSifSetMSFlag)
    li $a0,0x6d666973      # "sifm"
    li $a1,0x00006e61      # "an\0\0"
    bal find_lib
    nop
    beqz $v0,fail_stop
    nop
    lw $t0,48($v0)         # ordinal 7: 20 + 7*4 = 48 -> sceSifSetDma
    lw $t1,52($v0)         # ordinal 8: 20 + 8*4 = 52 -> sceSifDmaStat
    lw $t2,108($v0)        # ordinal 22: 20 + 22*4 = 108 -> sceSifSetMSFlag
    sw $t0,0x630($sp)
    sw $t1,0x634($sp)
    sw $t2,0x638($sp)

    # Resolve intrman #17 (CpuSuspendIntr), #18 (CpuResumeIntr)
    li $a0,0x72746e69      # "intr"
    li $a1,0x006e616d      # "man\0"
    bal find_lib
    nop
    beqz $v0,fail_stop
    nop
    lw $t0,88($v0)         # ordinal 17: 20 + 17*4 = 88 -> CpuSuspendIntr
    lw $t1,92($v0)         # ordinal 18: 20 + 18*4 = 92 -> CpuResumeIntr
    sw $t0,0x63c($sp)
    sw $t1,0x648($sp)

    # Resolve sifcmd #11 (sceSifRemoveCmdHandler) and save old 0x80000003 handler!
    li $a0,0x63666973      # "sifc"
    li $a1,0x0000646d      # "md\0\0"
    bal find_lib
    nop
    beqz $v0,fail_stop
    nop
    lw $t0,64($v0)         # ordinal 11: 20 + 11*4 = 64 -> sceSifRemoveCmdHandler
    sw $t0,0x64c($sp)
    # Decode sys_table pointer from fn11[2] (lui) + fn11[3] (lw)
    lw $t1,8($t0)
    lh $t2,12($t0)
    sll $t1,$t1,16
    addu $t1,$t1,$t2
    lw $t1,0($t1)          # $t1 = SifCmdHandlerData_t *sys_table
    nop
    lw $t2,24($t1)         # sys_table[3].handler (0x80000003)
    lw $t3,28($t1)         # sys_table[3].hdata
    sw $s4,0x51e0($s0)     # arg[0] = raw_reader
    sw $t2,0x51e4($s0)     # arg[1] = old_handler
    sw $t3,0x51e8($s0)     # arg[2] = old_hdata

    # Resolve modload #10 (LoadModuleBuffer), #8 (StartModule)
    li $a0,0x6c646f6d      # "modl"
    li $a1,0x0064616f      # "oad\0"
    bal find_lib
    nop
    beqz $v0,fail_stop
    nop
    lw $t0,60($v0)         # ordinal 10: 20 + 10*4 = 60 -> LoadModuleBuffer
    lw $t1,52($v0)         # ordinal 8: 20 + 8*4 = 52 -> StartModule
    sw $t0,0x650($sp)
    sw $t1,0x654($sp)

    # 7. LOCATE ROM0:ROMDIR -> KERNEL -> EE SyscallTable (NO ROMVER!)
    lui $t0,0xbfc0
    lui $t1,0xbfc1
    li $t2,0x45534552      # "RESE"
    li $t3,0x00000054      # "T\0\0\0"
    li $t4,0x444d4f52      # "ROMD"
    li $t5,0x00005249      # "IR\0\0"
find_romdir:
    lw $t6,0($t0)
    lw $t7,4($t0)
    bne $t6,$t2,next_romdir
    nop
    bne $t7,$t3,next_romdir
    nop
    lw $t6,16($t0)
    lw $t7,20($t0)
    bne $t6,$t4,next_romdir
    nop
    beq $t7,$t5,found_romdir
    nop
next_romdir:
    addiu $t0,$t0,16
    bne $t0,$t1,find_romdir
    nop
    b fail_stop
    nop
found_romdir:
    move $t1,$zero         # cur_off = 0
    li $t2,0x4e52454b      # "KERN"
    li $t3,0x00004c45      # "EL\0\0"
walk_romdir:
    lw $t4,0($t0)
    lw $t5,4($t0)
    beqz $t4,fail_stop
    nop
    bne $t4,$t2,skip_romdir
    nop
    beq $t5,$t3,found_kernel
    nop
skip_romdir:
    lw $t6,12($t0)         # entry size
    addiu $t0,$t0,16
    addiu $t6,$t6,15
    andi $t6,$t6,0xfff0
    b walk_romdir
    addu $t1,$t1,$t6
found_kernel:
    lui $t0,0xbfc0
    addu $t0,$t0,$t1       # $t0 = ROM0:KERNEL base
    # Scan KERNEL + 0x280..0x360 for sll $v1,$v1,2; lui $k0,0x800X; addu $k0,$k0,$v1; lw $k0,OFF($k0)
    addiu $t1,$t0,0x280
    addiu $t2,$t0,0x360
    li $t3,0x00031880
    li $t4,0x0343d021
    li $t5,0x8f5a
find_sct:
    lw $t6,0($t1)
    lw $t7,8($t1)
    bne $t6,$t3,next_sct
    nop
    bne $t7,$t4,next_sct
    nop
    lw $t6,12($t1)
    srl $t7,$t6,16
    beq $t7,$t5,found_sct
    nop
next_sct:
    addiu $t1,$t1,4
    bne $t1,$t2,find_sct
    nop
    b fail_stop
    nop
found_sct:
    lw $t2,4($t1)          # lui $k0, HI
    lh $t3,12($t1)         # signed LO
    sll $t2,$t2,16
    addu $t2,$t2,$t3       # $t2 = sct_kseg0 (0x8001xxxx)
    lui $t3,0x1fff
    ori $t3,$t3,0xffff
    and $s2,$t2,$t3        # $s2 = sct_phys (0x0001xxxx)

    # 8. BUILD EE HANDOFF PAYLOAD, METADATA & 7-ENTRY SIF DMA
    # Zero 80 words at $s0 + 0x5000
    addiu $t1,$s0,0x5000
    li $t3,80
zero_loop:
    sw $zero,0($t1)
    addiu $t1,$t1,4
    addiu $t3,$t3,-1
    bnez $t3,zero_loop
    nop

    # 4 words at $s0 + 0x5000: 0x81EF0020 (kseg0 address of kernel_syscall_hook)
    lui $t1,0x81ef
    ori $t1,$t1,0x0020
    sw $t1,0x5000($s0)
    sw $t1,0x5004($s0)
    sw $t1,0x5008($s0)
    sw $t1,0x500c($s0)

    # $s0 + 0x5020 -> EE 0x01F00100: sct_kseg0
    sw $t2,0x5020($s0)

    # Copy 5 original 4-word SyscallTable slices from ROM0:KERNEL + sct_phys
    # into $s0 + 0x5030..0x507F (EE 0x01F00110..0x01F0015F)
    addu $t0,$t0,$s2       # $t0 = ROM0:KERNEL + sct_phys
    addiu $t1,$s0,0x5030
    bal copy_slice
    addiu $a0,$t0,0x010    # slice 0: syscalls 0x04..0x07
    bal copy_slice
    addiu $a0,$t0,0x050    # slice 1: syscalls 0x14..0x17
    bal copy_slice
    addiu $a0,$t0,0x0a0    # slice 2: syscalls 0x28..0x2B
    bal copy_slice
    addiu $a0,$t0,0x130    # slice 3: syscalls 0x4C..0x4F
    bal copy_slice
    addiu $a0,$t0,0x190    # slice 4: syscalls 0x64..0x67

    # Set up args at $s0 + 0x50a4 (EE 0x01F00184)
    addiu $t0,$s0,0x50a4
    li $t1,1
    sw $t1,0($t0)
    lui $t1,0x01f0
    ori $t1,$t1,0x0190
    sw $t1,4($t0)
    sw $zero,8($t0)
    li $t1,0x3a30636d      # "mc0:"
    sw $t1,12($t0)
    li $t1,0x4f4f422f      # "/BOO"
    sw $t1,16($t0)
    li $t1,0x4f422f54      # "T/BO"
    sw $t1,20($t0)
    li $t1,0x452e544f      # "OT.E"
    sw $t1,24($t0)
    li $t1,0x0000464c      # "LF\0\0"
    sw $t1,28($t0)

    # Build 7 DMA packets at $s0 + 0x5200
    addiu $t0,$s0,0x5200
    # packet 0: ee_handoff -> 0x01EF0000
    addiu $t1,$s0,0x800 + SHIM_OFFSET
    sw $t1,0($t0)
    lui $t1,0x01ef
    sw $t1,4($t0)
    li $t1,SHIM_BYTES
    sw $t1,8($t0)
    sw $zero,12($t0)
    # packet 1: metadata + args -> 0x01F00100 (0xC0 bytes)
    addiu $t1,$s0,0x5020
    sw $t1,16($t0)
    lui $t1,0x01f0
    ori $t1,$t1,0x0100
    sw $t1,20($t0)
    li $t1,0xc0
    sw $t1,24($t0)
    sw $zero,28($t0)
    # packets 2..6: patch the 5 SyscallTable slices in EE RAM
    addiu $t2,$s0,0x5000
    li $t3,16
    sw $t2,32($t0); addiu $t1,$s2,0x010; sw $t1,36($t0); sw $t3,40($t0); sw $zero,44($t0)
    sw $t2,48($t0); addiu $t1,$s2,0x050; sw $t1,52($t0); sw $t3,56($t0); sw $zero,60($t0)
    sw $t2,64($t0); addiu $t1,$s2,0x0a0; sw $t1,68($t0); sw $t3,72($t0); sw $zero,76($t0)
    sw $t2,80($t0); addiu $t1,$s2,0x130; sw $t1,84($t0); sw $t3,88($t0); sw $zero,92($t0)
    sw $t2,96($t0); addiu $t1,$s2,0x190; sw $t1,100($t0); sw $t3,104($t0); sw $zero,108($t0)

    # Clear stale MSFLAG bits and submit DMA under intrman lock
    lui $a0,0x3000
    ori $a0,$a0,0xffff
    lw $t9,0x638($sp)      # sceSifSetMSFlag
    nop
    jalr $t9
    nop
    li $s6,20000
submit_dma:
    addiu $a0,$sp,0x640
    lw $t9,0x63c($sp)      # CpuSuspendIntr
    nop
    jalr $t9
    nop
    addiu $a0,$s0,0x5200
    li $a1,7
    lw $t9,0x630($sp)      # sceSifSetDma
    nop
    jalr $t9
    nop
    move $s7,$v0
    lw $a0,0x640($sp)
    lw $t9,0x648($sp)      # CpuResumeIntr
    nop
    jalr $t9
    nop
    bnez $s7,dma_submitted
    nop
    addiu $s6,$s6,-1
    bnez $s6,submit_dma
    nop
    b fail_stop
    nop
dma_submitted:
    bltz $s7,fail_stop
    nop
    li $s6,2000000
dma_wait_loop:
    move $a0,$s7
    lw $t9,0x634($sp)      # sceSifDmaStat
    nop
    jalr $t9
    nop
    bltz $v0,dma_done
    nop
    addiu $s6,$s6,-1
    bnez $s6,dma_wait_loop
    nop
    b fail_stop
    nop
dma_done:
    jalr $s1               # FlushIcache
    nop
    li $a0,0x80000003
    lw $t9,0x64c($sp)      # sceSifRemoveCmdHandler
    nop
    jalr $t9
    nop
    addiu $a0,$s0,0x800
    lw $t9,0x650($sp)      # LoadModuleBuffer
    nop
    jalr $t9
    nop
    blez $v0,fail_stop
    nop
    move $s7,$v0
    move $a0,$s7
    li $a1,12              # 12 bytes: { raw_reader, old_handler, old_hdata }
    addiu $a2,$s0,0x51e0
    move $a3,$zero
    addiu $t0,$sp,0x644
    sw $zero,0($t0)
    sw $t0,16($sp)
    lw $t9,0x654($sp)      # StartModule
    nop
    jalr $t9
    nop
    bltz $v0,fail_stop
    nop
    lw $ra,0x600($sp)
    lw $s0,0x608($sp)
    lw $s1,0x60c($sp)
    lw $s2,0x610($sp)
    lw $s3,0x614($sp)
    lw $s4,0x618($sp)
    lw $s5,0x61c($sp)
    lw $s6,0x620($sp)
    lw $s7,0x624($sp)
    lw $fp,0x628($sp)
    addiu $sp,$sp,0x800
    move $v0,$zero
    jr $ra
    nop

# Walk LOADCORE's iop_library_t linked list (head in $s3, prev at offset 0).
# Inputs: $a0 = name[0..3], $a1 = name[4..7]. Returns table ptr in $v0 or 0.
find_lib:
    move $v0,$s3
find_lib_loop:
    beqz $v0,find_lib_done
    nop
    lw $t0,12($v0)
    lw $t1,16($v0)
    bne $t0,$a0,find_lib_next
    nop
    beq $t1,$a1,find_lib_done
    nop
find_lib_next:
    lw $v0,0($v0)
    b find_lib_loop
    nop
find_lib_done:
    jr $ra
    nop

copy_slice:
    lw $t4,0($a0); lw $t5,4($a0); lw $t6,8($a0); lw $t7,12($a0)
    sw $t4,0($t1); sw $t5,4($t1); sw $t6,8($t1); sw $t7,12($t1)
    jr $ra
    addiu $t1,$t1,16

fail_stop:
    b fail_stop
    nop
