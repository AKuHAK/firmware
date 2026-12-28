#!/usr/bin/env python3
"""Build a 64 MB raw 528-byte/page PCSX2 memory card image from OpenGate data + BOOT.ELF."""
import pathlib, re, struct, sys

HERE = pathlib.Path(__file__).resolve().parent
DATA_INC = HERE.parent / "src/ps2/opengate_builtin_data.inc"
IRX_INC = HERE.parent / "src/ps2/opengate_boot_irx.inc"
MC_IRX_INC = HERE / "opengate_mc_boot_irx.inc"
MC_STAGE2_INC = HERE / "opengate_mc_stage2.inc"
ECC_HEADER = HERE.parent / "src/ps2/card_emu/opengate_ecc_layout.h"

CARD_PAGES = 16384
IRX_BASE_PAGE = 16288
STAGE2_BASE_PAGE = 16340
MAX_ELF_PAGES = 16162


def elf_logical_to_phys(p: int) -> int:
    if p < 508:
        return 86 + p
    if p < 10198:
        off = p - 508
        return 596 + (off // 510) * 512 + (off % 510)
    return 10324 + (p - 10198)

ECC_TABLE = [
    0x00,0x87,0x96,0x11,0xa5,0x22,0x33,0xb4,0xb4,0x33,0x22,0xa5,0x11,0x96,0x87,0x00,
    0xc3,0x44,0x55,0xd2,0x66,0xe1,0xf0,0x77,0x77,0xf0,0xe1,0x66,0xd2,0x55,0x44,0xc3,
    0xd2,0x55,0x44,0xc3,0x77,0xf0,0xe1,0x66,0x66,0xe1,0xf0,0x77,0xc3,0x44,0x55,0xd2,
    0x11,0x96,0x87,0x00,0xb4,0x33,0x22,0xa5,0xa5,0x22,0x33,0xb4,0x00,0x87,0x96,0x11,
    0xe1,0x66,0x77,0xf0,0x44,0xc3,0xd2,0x55,0x55,0xd2,0xc3,0x44,0xf0,0x77,0x66,0xe1,
    0x22,0xa5,0xb4,0x33,0x87,0x00,0x11,0x96,0x96,0x11,0x00,0x87,0x33,0xb4,0xa5,0x22,
    0x33,0xb4,0xa5,0x22,0x96,0x11,0x00,0x87,0x87,0x00,0x11,0x96,0x22,0xa5,0xb4,0x33,
    0xf0,0x77,0x66,0xe1,0x55,0xd2,0xc3,0x44,0x44,0xc3,0xd2,0x55,0xe1,0x66,0x77,0xf0,
    0xf0,0x77,0x66,0xe1,0x55,0xd2,0xc3,0x44,0x44,0xc3,0xd2,0x55,0xe1,0x66,0x77,0xf0,
    0x33,0xb4,0xa5,0x22,0x96,0x11,0x00,0x87,0x87,0x00,0x11,0x96,0x22,0xa5,0xb4,0x33,
    0x22,0xa5,0xb4,0x33,0x87,0x00,0x11,0x96,0x96,0x11,0x00,0x87,0x33,0xb4,0xa5,0x22,
    0xe1,0x66,0x77,0xf0,0x44,0xc3,0xd2,0x55,0x55,0xd2,0xc3,0x44,0xf0,0x77,0x66,0xe1,
    0x11,0x96,0x87,0x00,0xb4,0x33,0x22,0xa5,0xa5,0x22,0x33,0xb4,0x00,0x87,0x96,0x11,
    0xd2,0x55,0x44,0xc3,0x77,0xf0,0xe1,0x66,0x66,0xe1,0xf0,0x77,0xc3,0x44,0x55,0xd2,
    0xc3,0x44,0x55,0xd2,0x66,0xe1,0xf0,0x77,0x77,0xf0,0xe1,0x66,0xd2,0x55,0x44,0xc3,
    0x00,0x87,0x96,0x11,0xa5,0x22,0x33,0xb4,0xb4,0x33,0x22,0xa5,0x11,0x96,0x87,0x00,
]


def calc_ecc12(data: bytes) -> bytes:
    out = bytearray(12)
    for b in range(4):
        e0 = e1 = e2 = 0
        chunk = data[b * 128:(b + 1) * 128]
        for i, byte in enumerate(chunk):
            c = ECC_TABLE[byte]
            e0 ^= c
            if c & 0x80:
                e1 ^= (~i) & 0xFF
                e2 ^= i
        out[b * 3 + 0] = (~e0) & 0x77
        out[b * 3 + 1] = (~e1) & 0x7F
        out[b * 3 + 2] = (~e2) & 0x7F
    return bytes(out)


def load_pages(inc_path: pathlib.Path) -> dict:
    txt = inc_path.read_text()
    pm = re.search(r"gb_pages\[\]\s*=\s*\{(.*?)\};", txt, re.S)
    bm = re.search(r"gb_blob\[\]\s*=\s*\{(.*?)\};", txt, re.S)
    entries = [(int(a.rstrip("u"), 0), int(b.rstrip("u"), 0))
               for a, b in re.findall(r"\{\s*(0x[0-9a-fA-F]+u?|\d+u?)\s*,\s*(0x[0-9a-fA-F]+u?|\d+u?)\s*\}", pm.group(1))]
    blob = bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\d+", bm.group(1)))
    pages = {}
    for pg, off in entries:
        if pg >= 0x80000000:
            continue
        out = bytearray()
        p = off
        while len(out) < 512:
            t = blob[p]; p += 1
            ln = (t & 127) + 1
            if t & 128:
                out.extend([blob[p]] * ln); p += 1
            else:
                out.extend(blob[p:p + ln]); p += ln
        pages[pg] = bytes(out)
    return pages


def load_c_bytes(inc_path: pathlib.Path, sym: str) -> bytes:
    txt = inc_path.read_text()
    m = re.search(rf"{sym}\[\d+\]\s*=\s*\{{(.*?)\}};", txt, re.S)
    return bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(1)))


def main():
    args = sys.argv[1:]
    use_mmce = False
    if "--mmce" in args:
        use_mmce = True
        args.remove("--mmce")
    if len(args) == 1:
        elf = None
        out_path = pathlib.Path(args[0])
    elif len(args) == 2:
        elf = pathlib.Path(args[0]).read_bytes()
        out_path = pathlib.Path(args[1])
    else:
        sys.exit(f"usage: {sys.argv[0]} [--mmce] [<BOOT.ELF>] <out.bin>")

    pages = load_pages(DATA_INC)
    if use_mmce:
        irx = load_c_bytes(IRX_INC, "og_boot_irx")
    else:
        irx = load_c_bytes(MC_IRX_INC, "og_mc_boot_irx")
        stage2 = load_c_bytes(MC_STAGE2_INC, "og_mc_stage2").ljust(2048, b"\x00")
        for k in range(4):
            pages[STAGE2_BASE_PAGE + k] = stage2[k * 512:(k + 1) * 512]

    ecc_txt = ECC_HEADER.read_text()
    trig_page = int(re.search(r"OPENGATE_ECC_TRIGGER_PAGE\s+(\d+)u?", ecc_txt).group(1))
    b9 = int(re.search(r"OPENGATE_ECC_B9\s+(0x[0-9a-fA-F]+)u?", ecc_txt).group(1), 0)
    b10 = int(re.search(r"OPENGATE_ECC_B10\s+(0x[0-9a-fA-F]+)u?", ecc_txt).group(1), 0)
    b11 = int(re.search(r"OPENGATE_ECC_B11\s+(0x[0-9a-fA-F]+)u?", ecc_txt).group(1), 0)

    for i in range(0, len(irx), 512):
        pages[IRX_BASE_PAGE + i // 512] = irx[i:i + 512].ljust(512, b"\x00")
    if elf is not None:
        max_bytes = MAX_ELF_PAGES * 512
        if len(elf) > max_bytes:
            sys.exit(f"BOOT.ELF too large for 8 MB card: {len(elf)} > {max_bytes} bytes")
        for i in range(0, len(elf), 512):
            pg = elf_logical_to_phys(i // 512)
            assert pg not in pages, f"ELF page {pg} collides with filesystem page"
            pages[pg] = elf[i:i + 512].ljust(512, b"\x00")

    erased_page = b"\xff" * 528
    with out_path.open("wb") as f:
        for pg in range(CARD_PAGES):
            data = pages.get(pg)
            if data is None:
                f.write(erased_page)
            else:
                spare = bytearray(calc_ecc12(data) + b"\xff\xff\xff\xff")
                if pg == trig_page:
                    spare[9] = b9
                    spare[10] = b10
                    spare[11] = b11
                f.write(data)
                f.write(spare)
    elf_len = len(elf) if elf is not None else 0
    mode = "mmce" if use_mmce else "no-mmce"
    print(f"wrote {out_path} ({CARD_PAGES * 528} bytes, 8 MB, {mode}), irx={len(irx)} B, elf={elf_len} B")


if __name__ == "__main__":
    main()
