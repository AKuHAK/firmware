# OpenGate — Built-in PS2 Bootloader for sd2psx-firmware

OpenGate is a built-in virtual **8 MB** memory card (`16,384` pages) inside RP2040 firmware (`sd2psXtd` / `ReNavi`) for early loading of a user `BOOT.ELF` on PlayStation 2 without installing `FreeMcBoot` on a card.

This branch (`opengate`) is synchronized with **ReNavi** (`sd2psx-firmware`) and reworked relative to `amxcs/OpenGate`: hardcoded `ROMVER` offset tables have been removed, all IOP/EE addresses are resolved dynamically by signature, donor `base_card_pages.bin` and `0x80000000` shadow pages have been removed in favor of a pure synthetic 8 MB generator, noisy SD debug logs are disabled by default, and flash usage is sharply reduced.

---

## 1. Key Differences from `amxcs/OpenGate`

| Area | `amxcs/OpenGate` | This Branch |
| --- | --- | --- |
| `ROMVER` dependence | Version-specific offset tables, profiles, and probes | **ROMVER-free**: dynamic signature lookup across BootROMs |
| Card image size & source | 64 MB donor `base_card_pages.bin` | **Synthetic 8 MB** (`16,384` pages) from `gen_builtin_data.py` |
| `opengate_builtin_data.inc` | 1,468 pages (~483 KB blob) | **95 pages (~25 KB blob)** — ~458 KB Flash saved, zero shadow pages |
| `boot.irx` size | 16,821 bytes | **11,301 B** (23 pages, MMCE) / **6,685 B** (14 pages, `OPENGATE_NO_MMCE`) |
| SD debug logging | `OGLOG.TXT` / `GATEB/OB2*.BIN` enabled | Off by default (`OPENGATE_DEBUG_LOGS=OFF` → `OPENGATE_QUIET=1`) |
| Cross-core flags | Plain booleans | `__atomic_load_n` / `__atomic_store_n` for `opengate_active` and `opengate_pending` |
| Upstream base | Older `sd2psXtd` 1.5.0 | Merged with `renavi/main` (`06af472`) |

---

## 2. Boot Architecture

```mermaid
flowchart TD
    A["PS2 BootROM (OSDSYS / XMCMAN / MCMAN)"] -->|"Reads virtual 8 MB card"| B["RP2040: opengate_builtin.c"]
    B -->|"Pages 0..85 (53 = ECC trigger, 58 = fake descriptors, 84..85 = stage1)"| C["stage1.S @ 0x00008FE0 (sysclib)"]
    C -->|"Finds sysmem (0x41c00000 + 'sysmem') -> AllocSysMemory"| D["stage2_trampoline.S (pages 16340..16343)"]
    D -->|"Restores 0x8FE0 from pages 16330..16331"| D
    D -->|"Finds mcman_initcache (0x2409ffff, 0x24080023) -> DESCRIPTORS/BUFFERS"| D
    D -->|"Walks LOADCORE GetLibraryEntryTable()"| D
    D -->|"Scans ROMDIR -> KERNEL -> SyscallTable"| E["ee_handoff.S @ 0x01EF0000 / 0x81EF0020"]
    D -->|"Loads boot.irx (pages 16288..)"| F["boot.irx (IOP)"]
    E -->|"Hooks first user-space syscall (passes ISR EPC >= 0x80000000)"| G["mini_loader @ 0x00084000"]
    F -->|"Raw pages 86..16287 (7.89 MB) or optional MMCE on sd2psx"| H["Loads BOOT.ELF"]
    F -->|"Reads page 16351 (OPENGATE_HANDOVER_PAGE)"| I["RP2040 switches back to normal card"]
    G --> H
```

---

## 3. Virtual Memory Card Page Map (8 MB)

Generated synthetically by `ps2_boot/gen_builtin_data.py` — no donor `base_card_pages.bin` and no `0x80000000` shadow pages.

| Pages | Purpose |
| --- | --- |
| `0` | Standard 8 MB Sony PS2 superblock (`8,192` clusters, `16,384` pages) |
| `16..17` | Indirect FAT cluster (`ifc_cl = 8`) |
| `18..59` | Minimal FAT chain for synthetic 22-cluster root directory |
| `53` | ECC correction trigger (syndrome `0x70, 0xBA, 0xC5`, bytes generated in `opengate_ecc_layout.h`) |
| `58` | Fake `MCMAN` cache descriptor table redirecting to `0x00008FE0` (`sysclib`) |
| `84..85` | `stage1.bin` (1,024 bytes) |
| `86..16287` | `BOOT.ELF` payload (**16,162 usable pages = 7.89 MB** via O(1) mapping skipping the 20 two-page rootdir clusters `594..595` .. `10322..10323`; up to 29 MB via optional MMCE on `sd2psx`) |
| `16288..` | `boot.irx` (11,301 B / 23 pages for `sd2psx` MMCE; **6,685 B / 14 pages** for regular 8 MB card `OPENGATE_NO_MMCE`) |
| `16330..16331` | Backup of original 1,024 bytes of `sysclib` (`IOP 0x8FE0..0x93DF`) |
| `16340..16343` | `stage2_trampoline.bin` (1,856 bytes) |
| `16351` | `OPENGATE_HANDOVER_PAGE` — signals RP2040 to return to the normal card |
| `16352..16383` | Standard 8 MB backup blocks `1022..1023` (untouched) |

---

## 4. Components

### 4.1. `ps2_boot/stage1.S`
- Placed at `0x00008FE0` (`sysclib`).
- Accepts caller return address `$t1` anywhere in `0x00040000..0x0007FFFF` (covers `MCMAN 1.00/1.01`, standard `1.10–2.50`, DEX, and DESR).
- Reads the raw page-reader target directly from the caller's `jal` instruction instead of a `ROMVER` table.
- Dynamically locates the `sysmem` export table (`0x41c00000` + `"sysmem\0\0"`) and calls `AllocSysMemory` (ordinal 4).

### 4.2. `ps2_boot/stage2_trampoline.S`
- Reads `boot.irx` from pages `16288..` and the `0x8FE0` backup from pages `16330..16331`.
- Restores the original 1,024 bytes of `sysclib` at `0x8FE0`.
- Scans for `mcman_initcache` (`0x2409ffff, 0x24080023`) and decodes `DESCRIPTORS` and `BUFFERS` (36 cache entries).
- Walks `LOADCORE` `GetLibraryEntryTable()` to locate active `intrman`, `sifman`, `sifcmd`, and `modload`.
- Saves the `0x80000003` handler from `sifcmd` (ordinal 11).
- Scans `ROMDIR -> KERNEL -> SyscallTable` and DMAs `ee_handoff` plus 5 `SyscallTable` slices (`+0x010, +0x050, +0x0A0, +0x130, +0x190`) to EE RAM.

### 4.3. `ps2_boot/boot_irx/src/ee_handoff.S`
- `_start` at `0x01EF0000`, `kernel_syscall_hook` at `0x81EF0020`.
- Passes through ISR calls where `EPC >= 0x80000000`.
- On the first user-space syscall, restores `SyscallTable` and executes `eret` to `0x01EF0000`.
- Includes a pure-assembly `mini_loader` at `0x00084000` (no external `sdk_loader.bin` blob).

### 4.4. `ps2_boot/boot_irx/src/main.c`
Two variants are built from the same source:
- **`OPENGATE_NO_MMCE` (regular 8 MB memory card, `6,685` B / 14 pages)**: strips `mmce_reader.h` and `mmce_transport.h`, skips MMCE probing/timeout and the `OPENGATE_HANDOVER_PAGE` read, and reads `BOOT.ELF` directly via `READ_RAW_PAGE` with the O(1) `elf_logical_to_phys()` mapping across pages `86..16287` (**7.89 MB**).
- **MMCE (`sd2psx`, `11,301` B / 23 pages)**: adds optional MMCE (`XSIO2MAN >= 0x102`) for faster chunked transfers and `BOOT.ELF` files up to 29 MB, falling back to raw `READ_RAW_PAGE` when `XSIO2MAN` is missing or older, and reads `OPENGATE_HANDOVER_PAGE` (`16351`) once complete.

### 4.5. RP2040 Firmware (`src/ps2/`, `sd2psx` only)
- Only needed when running OpenGate from `sd2psx` (not used on a regular physical 8 MB card).
- `opengate_builtin.{c,h}`: streams the synthetic 8 MB virtual card pages, `boot.irx`, and `BOOT.ELF` (using the inverse `elf_phys_to_logical()` mapping) without buffering 8 MB in RAM.
- `ps2_cardman.c`: atomic `opengate_active` and `opengate_pending` flags; mounts `PS2_CARD_SIZE_8M`.
- `card_emu/ps2_mc_commands.c`: dynamically injects page `53` ECC bytes from `opengate_ecc_layout.h`.
- `card_emu/ps2_mc_data_interface.c`: spin wait increased from `500000U` to `5000000U`.
- CMake options:
  - `OPENGATE_BIOS220_AUTH_RESET=ON` — two-phase reset detection.
  - `OPENGATE_DEBUG_LOGS=OFF` — disables SD writes to `OGLOG.TXT` / `GATEB/OB2*.BIN`.

---

## 5. MMCE (`sd2psx`) vs Regular 8 MB Memory Card

| Behavior | `sd2psx` (MMCE) | Regular 8 MB Memory Card |
| --- | --- | --- |
| `BOOT.ELF` transport | **MMCE** (`XSIO2MAN >= 0x102`, large chunk reads from `sd:/BOOT/BOOT.ELF`); falls back to raw `86..16287` on BootROMs without `XSIO2MAN` | Always **raw `MCMAN` page reads** from pages `86..16287` |
| Max `BOOT.ELF` size | Up to **29 MB** (via MMCE) | Up to **7.89 MB** (`16,162` pages) |
| Handover (`page 16351`) | RP2040 switches Slot 1 back to your normal virtual card automatically after loading `BOOT.ELF` | No-op; card stays mounted as the boot card |
| Saves & PS2 Browser | Full normal card in Slot 1 after boot; OpenGate re-arms on every cold boot / reset | Keep saves on **Slot 2** (or unplug after boot); browsing Slot 1 triggers page `53` ECC again |
| ECC trigger (`page 53`) | Injected dynamically by RP2040 firmware (`ps2_mc_commands.c`) | Stored statically in flash; must be written using MCA raw 528-byte/page restore |
| Updating `BOOT.ELF` | Replace `BOOT/BOOT.ELF` on the microSD card | Rebuild the 8 MB image with `make_pcsx2_mcd.py` and re-flash via MCA |

---

## 6. BootROM Compatibility Audit (102 Dumps)

Static audit across all 102 `.bin` files in `BOOTromcollection-20261227T193929Z-1-001` (`0100`–`0250`, CEX `C`: 66, DEX `D`: 25, Arcade `Z`: 7, PSX DESR `0180`/`0210`):

- **Pre-`SYSCLIB` layout**: **1 unique layout** across all 102/102 dumps (`SYSCLIB` signature at `0x8FE0` is invariant).
- **`mcman_initcache` (`0x2409ffff, 0x24080023`) decode**: **0 failures** (all 102/102 dumps use `lui`/`addiu` for `DESCRIPTORS` and `BUFFERS`).
- **`ROM0:KERNEL` `SyscallTable` lookup at `0x2EC`**: **0 failures** across all 102/102 dumps.
- **No `XMCMAN` (17 dumps)**: early `0100`/`0101`, PSX DESR (`0180`, `0210`), PS3 (`0220JD20121227`), and Arcade `0100TZ`. All 17 include `MCMAN` + `OSDSYS`, which `stage2_trampoline.S` supports.
- **No `XSIO2MAN` (10 dumps)**: early `0100`/`0101`, PSX DESR (`0180`, `0210`), and PS3 (`0220JD20121227`). `boot.irx` automatically falls back to raw page reads (`86..16287`).

---

## 7. Building

### Generate OpenGate Data (`ps2_boot/`)
Build `stage1.bin`, `stage2_trampoline.bin`, and `boot.irx` with `ghcr.io/ps2homebrew/ps2homebrew:v1.0` (`ee-as` / `iop-gcc` / `iop-as`), then pack the synthetic 8 MB table with host `python3`:

```sh
python3 ps2_boot/gen_builtin_data.py src/ps2/opengate_builtin_data.inc
```

### Build RP2040 Firmware (`sd2psx.uf2`)
```sh
podman run --rm -v "$PWD":/src -w /src ghcr.io/sd2psxtd/sd2psxtd-dev:latest sh -c \
  'cmake -B /tmp/fw-build -DCMAKE_BUILD_TYPE=Release -DVARIANT=SD2PSX -G "Unix Makefiles" && cmake --build /tmp/fw-build -j4'
```

### Host Unit Tests
```sh
sh tests/ps1/run_tests.sh && sh tests/mca/run_tests.sh && sh tests/extent_map/run_tests.sh
```

---

## 8. Testing in PCSX2

No physical memory card or `sd2psx` hardware is required. Generate an **8 MB** raw `.ps2` image (`8,650,752` bytes, 528 bytes/page: 512 data + 16 ECC/spare):

```sh
python3 ps2_boot/make_pcsx2_mcd.py path/to/BOOT.ELF "$HOME/Library/Application Support/PCSX2/memcards/opengate_test.ps2"
```

### DEX / Arcade KeyStore Note
Upstream `PCSX2-magicgate-arm64.app` originally hardcoded `readAndDecryptKeyStore(1)` (CEX retail keys) in `CDVD.cpp:1270` and ignored `data == 0` in `MemoryCardProtocol::AuthKeySelect()`. The local fork now selects `KeyStore` by `BiosConsoleType` (`romver[5]`: `'D'` → `0` DEX, `'Z'` → `3` Arcade, else `1` CEX) and handles `data == 0` → `dex_key`.

---

## 9. Installing on a Regular 8 MB PS2 Memory Card (Non-sd2psx)

> **Card size requirement:** OpenGate uses a synthetic **8 MB** layout (`16,384` pages), so it fits directly on standard **official 8 MB Sony PS2 memory cards**.

### Step 1 — Download or build the 8 MB image
- Download `opengate-8mb-card.zip` from **GitHub Actions** artifacts / **Releases** (contains the lean `OPENGATE_NO_MMCE` `opengate-8mb-base.bin` + `make_pcsx2_mcd.py`), **or**
- Build directly with your `BOOT.ELF` (max **7.89 MB** on a physical 8 MB card; pass `--mmce` only if you want the MMCE build instead):

```sh
python3 ps2_boot/make_pcsx2_mcd.py path/to/BOOT.ELF opengate-8mb.bin
```

To generate a base image without an embedded ELF:

```sh
python3 ps2_boot/make_pcsx2_mcd.py opengate-8mb-base.bin
```

### Step 2 — Flash with Memory Card Annihilator (MCA)
1. Copy `opengate-8mb.bin` to a USB drive (`mass:/`).
2. Launch **Memory Card Annihilator (MCA)** on a PS2 with existing homebrew access (e.g. `wLaunchELF`, `FreeDVDBoot`, `FreeMcBoot`).
3. Select the target **8 MB** memory card slot → **Restore MC image** → choose `opengate-8mb.bin`.
4. **Important:** You must use raw image restore (528 bytes/page) so MCA writes the custom ECC bytes on page `53`. Copying files via the PS2 Browser or `wLaunchELF` will **not** work.

### Recovery
The card is not damaged physically. To return it to normal use at any time, format it with **Memory Card Annihilator (MCA)**.
