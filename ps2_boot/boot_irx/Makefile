PS2DEV ?= /usr/local/ps2dev
PS2SDK ?= $(PS2DEV)/ps2sdk

IOP_BIN = boot.irx
IOP_OBJS = src/main.o src/imports.o
IOP_CFLAGS += -std=gnu99 -Os -fomit-frame-pointer -fno-asynchronous-unwind-tables -fno-unwind-tables
IOP_OPTFLAGS = -Os -fomit-frame-pointer -fno-asynchronous-unwind-tables -fno-unwind-tables
IOP_DBGINFOFLAGS =

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
