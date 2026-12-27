.set noreorder
.set noat

.macro IMP_START name, ver
    .section .text
    .align 2
    .word 0x41e00000
    .word 0
    .word \ver
    .ascii "\name"
    .align 2
.endm

.macro IMP_ENTRY ord, sym
    .globl \sym
\sym:
    jr $ra
    .word 0x24000000 + \ord
.endm

.macro IMP_END
    .word 0
    .word 0
.endm

IMP_START "intrman\0", 0x102
    IMP_ENTRY 17, CpuSuspendIntr
    IMP_ENTRY 18, CpuResumeIntr
IMP_END

IMP_START "loadcore", 0x101
    IMP_ENTRY 3, GetLibraryEntryTable
IMP_END

IMP_START "thbase\0\0", 0x101
    IMP_ENTRY 4, CreateThread
    IMP_ENTRY 5, DeleteThread
    IMP_ENTRY 6, StartThread
    IMP_ENTRY 33, DelayThread
    IMP_ENTRY 34, GetSystemTime
IMP_END

IMP_START "sifman\0\0", 0x101
    IMP_ENTRY 7, sceSifSetDma
    IMP_ENTRY 8, sceSifDmaStat
    IMP_ENTRY 21, sceSifGetMSFlag
    IMP_ENTRY 22, sceSifSetMSFlag
    IMP_ENTRY 24, sceSifSetSMFlag
IMP_END

IMP_START "sifcmd\0\0", 0x101
    IMP_ENTRY 10, sceSifAddCmdHandler
IMP_END
