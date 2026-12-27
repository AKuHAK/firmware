PS2DEV ?= /usr/local/ps2dev
PS2SDK ?= $(PS2DEV)/ps2sdk
EE_AS  ?= $(PS2DEV)/ee/bin/ee-as
EE_OC  ?= $(PS2DEV)/ee/bin/ee-objcopy
IOP_AS ?= $(PS2DEV)/iop/bin/iop-as
IOP_OC ?= $(PS2DEV)/iop/bin/iop-objcopy

.PHONY: all clean

all: ee_handoff boot_irx stages data

ee_handoff: boot_irx/src/ee_handoff.S
	$(EE_AS) -march=r5900 -mabi=eabi -EL -G0 boot_irx/src/ee_handoff.S -o /tmp/ee_handoff.o
	$(EE_OC) -O binary -j .text /tmp/ee_handoff.o /tmp/ee_handoff.bin
	python3 -c 'import pathlib, struct; \
		b = pathlib.Path("/tmp/ee_handoff.bin").read_bytes(); \
		b += b"\x00" * ((-len(b)) & 15); \
		w = struct.unpack(f"<{len(b)//4}I", b); \
		pathlib.Path("boot_irx/src/ee_handoff_size.h").write_text(f"#define EE_SHIM_BYTES {len(b)}u\n"); \
		lines = [",".join(f"0x{x:08x}" for x in w[i:i+8]) for i in range(0, len(w), 8)]; \
		pathlib.Path("boot_irx/src/ee_handoff_words.inc").write_text(".word " + "\n.word ".join(lines) + "\n"); \
		print(f"ee_handoff: {len(b)} bytes ({len(w)} words)")'

boot_irx: ee_handoff
	$(MAKE) -C boot_irx clean all PS2DEV=$(PS2DEV) PS2SDK=$(PS2SDK)
	python3 gen_boot_irx_inc.py boot_irx/boot.irx ../src/ps2/opengate_boot_irx.inc

stages: boot_irx
	$(IOP_AS) -march=r3000 -EL -G0 stage1.S -o /tmp/stage1.o
	$(IOP_OC) -O binary -j .text /tmp/stage1.o stage1.bin
	$(eval IRX_SIZE := $(shell python3 -c 'import pathlib; print(pathlib.Path("boot_irx/boot.irx").stat().st_size)'))
	$(eval IRX_PAGES := $(shell python3 -c 'print(($(IRX_SIZE) + 511) // 512)'))
	$(eval SHIM_BYTES := $(shell python3 -c 'import pathlib, re; print(re.search(r"(\d+)", pathlib.Path("boot_irx/src/ee_handoff_size.h").read_text()).group(1))'))
	$(eval SHIM_OFFSET := $(shell python3 -c 'import pathlib; irx=pathlib.Path("boot_irx/boot.irx").read_bytes(); shim=pathlib.Path("/tmp/ee_handoff.bin").read_bytes(); off=irx.find(shim[:32]); assert off >= 0, "shim not found in boot.irx"; print(off)'))
	$(IOP_AS) -march=r3000 -EL -G0 --defsym IRX_PAGES=$(IRX_PAGES) --defsym SHIM_OFFSET=$(SHIM_OFFSET) --defsym SHIM_BYTES=$(SHIM_BYTES) stage2_trampoline.S -o /tmp/stage2.o
	$(IOP_OC) -O binary -j .text /tmp/stage2.o stage2_trampoline.bin
	@echo "stage1=$$(wc -c < stage1.bin) B, stage2=$$(wc -c < stage2_trampoline.bin) B, IRX_PAGES=$(IRX_PAGES), SHIM_OFFSET=$(SHIM_OFFSET), SHIM_BYTES=$(SHIM_BYTES)"

data: stages
	python3 gen_builtin_data.py ../src/ps2/opengate_builtin_data.inc

clean:
	$(MAKE) -C boot_irx clean PS2DEV=$(PS2DEV) PS2SDK=$(PS2SDK)
	rm -f stage1.bin stage2_trampoline.bin /tmp/ee_handoff.o /tmp/ee_handoff.bin /tmp/stage1.o /tmp/stage2.o
