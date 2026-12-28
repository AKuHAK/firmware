/* OpenGate Universal PS2SDK IRX Boot Module (ROMVER-free)
 *
 * Uses standard MODLOAD imports (imports.lst) so it works on any PS2 BootROM
 * (CEX, DEX/TEST including DTL-H30002, DESR) without hardcoded ROM addresses.
 * Startup args passed by stage2_trampoline.S: { raw_reader, old_reboot_fn, old_reboot_data }.
 */
#include <intrman.h>
#include <irx.h>
#include <loadcore.h>
#include <sifcmd.h>
#include <sifman.h>
#include <tamtypes.h>
#include <thbase.h>
#include "ee_handoff_size.h"

typedef u8  uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;

IRX_ID("OpenGate_Boot", 2, 0);

typedef int (*read_raw_page_t)(int port, int slot, uint32_t page, void *buf);

static uint32_t og_raw, og_reboot_fn, og_reboot_data;
#define READ_RAW_PAGE ((read_raw_page_t)og_raw)

#define EE_HANDOFF_SHIM       0x01EF0000u
#define OPENGATE_HANDOVER_PAGE 16351u
#define EE_ELF_MAX_PAGES       16162u

static inline uint32_t elf_logical_to_phys(uint32_t p) {
    if (p < 508u) return 86u + p;
    if (p < 10198u) {
        uint32_t off = p - 508u;
        return 596u + (off / 510u) * 512u + (off % 510u);
    }
    return 10324u + (p - 10198u);
}
#define EE_MIN_LOAD_ADDR      0x00100000u
#define EE_STAGE_MIN          0x01000000u
#define EE_LOAD_LIMIT         EE_HANDOFF_SHIM
#define EE_PAYLOAD_BEACON_BIT 0x10000000u
#define EE_REBOOT_CID         0x80000003u

static inline __attribute__((always_inline)) uint32_t rd16(const uint8_t *p, uint32_t off) {
    return *(const uint16_t *)(p + off);
}

static inline __attribute__((always_inline)) uint32_t rd32(const uint8_t *p, uint32_t off) {
    return *(const uint32_t *)(p + off);
}

static __attribute__((noinline)) int dma_wait(int id) {
    if (id <= 0)
        return -1;
    for (uint32_t i = 0; i < 4000000u; ++i) {
        if (sceSifDmaStat(id) < 0)
            return 0;
    }
    return -1;
}

static __attribute__((noinline)) int dma_one(void *src, uint32_t dest, uint32_t size) {
    SifDmaTransfer_t dmat[1] __attribute__((aligned(16)));
    dmat[0].src = src;
    dmat[0].dest = (void *)dest;
    dmat[0].size = (int)size;
    dmat[0].attr = 0;
    int id = 0;
    for (uint32_t n = 0; id == 0 && n < 200000u; ++n) {
        int state;
        CpuSuspendIntr(&state);
        id = sceSifSetDma(dmat, 1);
        CpuResumeIntr(state);
    }
    return dma_wait(id);
}

#ifndef OPENGATE_NO_MMCE
#include "mmce_reader.h"
#endif

static __attribute__((noinline)) int read_elf_page(uint32_t page, uint8_t *buf) {
#ifndef OPENGATE_NO_MMCE
    if (mmce_active)
        return mmce_read_page(page, buf);
#endif
    if (page >= EE_ELF_MAX_PAGES)
        return -1;
    return READ_RAW_PAGE(0, 0, elf_logical_to_phys(page), buf);
}

static __attribute__((noinline)) int load_elf(uint32_t *rel) {
    uint8_t page_buf[512] __attribute__((aligned(16)));
    uint8_t packed[512] __attribute__((aligned(16)));
    if (read_elf_page(0, page_buf) < 0)
        return -4;

    if (page_buf[0] != 0x7F || page_buf[1] != 'E' ||
        page_buf[2] != 'L' || page_buf[3] != 'F' ||
        page_buf[4] != 1 || page_buf[5] != 1 || page_buf[6] != 1 ||
        rd16(page_buf, 16) != 2 || rd16(page_buf, 18) != 8 ||
        rd32(page_buf, 20) != 1 || rd16(page_buf, 40) != 52)
        return -1;

    uint32_t entry = rd32(page_buf, 24);
    uint32_t phoff = rd32(page_buf, 28);
    uint32_t phentsize = rd16(page_buf, 42);
    uint32_t phnum = rd16(page_buf, 44);
#ifndef OPENGATE_NO_MMCE
    const uint32_t file_limit = mmce_active ? (29u * 1024u * 1024u) : (EE_ELF_MAX_PAGES * 512u);
#else
    const uint32_t file_limit = EE_ELF_MAX_PAGES * 512u;
#endif
    if (phentsize != 32u || phnum == 0 || phnum > 8u ||
        phoff < 52u || (phoff & 3u) != 0 ||
        phoff > file_limit || phnum * 32u > file_limit - phoff)
        return -1;
#ifndef OPENGATE_NO_MMCE
    if (mmce_active && (phoff > mmce_length || phnum * 32u > mmce_length - phoff))
        return -1;
#endif

    struct segment { uint32_t offset, addr, filesz, memsz; };
    volatile struct segment segments[8];
    uint32_t load_count = 0, entry_found = 0, needs_stage = 0;
    uint32_t last_page = 0;
    if ((entry & 3u) != 0)
        return -1;

    for (uint32_t i = 0; i < phnum; ++i) {
        uint32_t header[8];
        for (uint32_t word = 0; word < 8u; ++word) {
            uint32_t pos = phoff + i * 32u + word * 4u;
            uint32_t page = pos / 512u;
            if (page != last_page && read_elf_page(page, page_buf) < 0)
                return -3;
            last_page = page;
            header[word] = rd32(page_buf, pos & 511u);
        }
        if (header[0] != 1u)
            continue;
        struct segment s = { header[1], header[2], header[4], header[5] };
        if (s.memsz == 0 || s.memsz < s.filesz ||
            s.addr < EE_MIN_LOAD_ADDR || s.addr >= EE_LOAD_LIMIT ||
            s.memsz > EE_LOAD_LIMIT - s.addr ||
            s.offset > file_limit || s.filesz > file_limit - s.offset)
            return -1;
#ifndef OPENGATE_NO_MMCE
        if (mmce_active && (s.offset > mmce_length || s.filesz > mmce_length - s.offset))
            return -1;
#endif
        if (entry >= s.addr && entry - s.addr < s.filesz)
            entry_found = 1;
        needs_stage |= (s.addr & 15u) || s.addr < EE_STAGE_MIN;
        uint32_t j = load_count;
        while (j != 0 && segments[j - 1u].addr > s.addr) {
            segments[j].offset = segments[j - 1u].offset;
            segments[j].addr = segments[j - 1u].addr;
            segments[j].filesz = segments[j - 1u].filesz;
            segments[j].memsz = segments[j - 1u].memsz;
            --j;
        }
        segments[j].offset = s.offset;
        segments[j].addr = s.addr;
        segments[j].filesz = s.filesz;
        segments[j].memsz = s.memsz;
        ++load_count;
    }

    if (load_count == 0 || !entry_found)
        return -1;
    for (uint32_t i = 1; i < load_count; ++i)
        if (segments[i].addr < segments[i - 1u].addr + segments[i - 1u].memsz)
            return -1;

    for (uint32_t i = 4; i < 12; ++i)
        rel[i] = 0;
    uint32_t memory_end = segments[load_count - 1u].addr + segments[load_count - 1u].memsz;
    if (needs_stage) {
        uint32_t base = segments[0].addr;
        uint32_t span = memory_end - base;
        uint32_t staging = EE_STAGE_MIN;
        if (span > EE_LOAD_LIMIT - EE_STAGE_MIN)
            return -1;
        if (staging < memory_end && base < staging + span) {
            staging = (memory_end + 15u) & ~15u;
            if (span > EE_LOAD_LIMIT - staging)
                return -1;
        }
        rel[10] = staging + span;
        rel[11] = base;
        if (rel[10] & 15u) {
            rel[4] = rel[10] & ~15u;
            rel[5] = rel[10] & 15u;
        }
        for (uint32_t done = 0; done < span;) {
            uint32_t n = span - done;
            if (n > sizeof(packed))
                n = sizeof(packed);
            uint32_t transfer = (n + 15u) & ~15u;
            for (uint32_t i = 0; i < transfer; ++i)
                packed[i] = 0;
            uint32_t start = base + done;
            for (uint32_t s = 0; s < load_count; ++s) {
                uint32_t first = segments[s].addr;
                uint32_t last = first + segments[s].filesz;
                if (first < start) first = start;
                if (last > start + n) last = start + n;
                while (first < last) {
                    uint32_t pos = segments[s].offset + first - segments[s].addr;
                    uint32_t page = pos / 512u;
                    uint32_t at = pos & 511u;
                    if (page != last_page && read_elf_page(page, page_buf) < 0)
                        return -3;
                    last_page = page;
                    uint32_t count = 512u - at;
                    if (count > last - first) count = last - first;
                    for (uint32_t i = 0; i < count; ++i)
                        packed[first - start + i] = page_buf[at + i];
                    first += count;
                }
            }
            for (uint32_t i = 0; i < transfer; i += 4u)
                rel[1] += *(const uint32_t *)(packed + i);
            uint32_t dma_size = n & ~15u;
            if (dma_size < n) {
                uint8_t *tail = (uint8_t *)(rel + 6);
                for (uint32_t i = dma_size; i < n; ++i)
                    tail[i - dma_size] = packed[i];
            }
            if (dma_size && dma_one(packed, staging + done, dma_size) < 0)
                return -2;
            done += n;
        }
        rel[0] = entry;
        rel[2] = staging;
        rel[3] = span;
        return 0;
    }

    rel[10] = memory_end;
    if (memory_end & 15u) {
        rel[4] = memory_end & ~15u;
        rel[5] = memory_end & 15u;
    }

    for (uint32_t segment = 0; segment < load_count; ++segment) {
        uint32_t p_offset = segments[segment].offset;
        uint32_t p_vaddr = segments[segment].addr;
        uint32_t p_filesz = segments[segment].filesz;
        uint32_t rounded_filesz = (p_filesz + 15u) & ~15u;
        uint32_t zero_end = segment + 1u < load_count ? segments[segment + 1u].addr :
                            p_vaddr + segments[segment].memsz;
        uint32_t done = 0;
        while (done < p_filesz) {
            uint32_t file_pos = p_offset + done;
            uint32_t chunk = p_filesz - done;
            uint8_t *data;
            if ((p_offset & 15u) == 0) {
                uint32_t page_index = file_pos / 512u;
                uint32_t in_page = file_pos & 511u;
                if ((page_index != last_page || done != 0) &&
                    read_elf_page(page_index, page_buf) < 0)
                    return -3;
                last_page = page_index;
                if (chunk > 512u - in_page)
                    chunk = 512u - in_page;
                data = page_buf + in_page;
            } else {
                if (chunk > sizeof(packed))
                    chunk = sizeof(packed);
                for (uint32_t copied = 0; copied < chunk;) {
                    uint32_t pos = file_pos + copied;
                    uint32_t page_index = pos / 512u;
                    uint32_t in_page = pos & 511u;
                    if (page_index != last_page && read_elf_page(page_index, page_buf) < 0)
                        return -3;
                    last_page = page_index;
                    uint32_t n = 512u - in_page;
                    if (n > chunk - copied) n = chunk - copied;
                    for (uint32_t i = 0; i < n; ++i)
                        packed[copied + i] = page_buf[in_page + i];
                    copied += n;
                }
                data = packed;
            }
            uint32_t transfer = (chunk + 15u) & ~15u;
            if ((p_vaddr + done) & 15u)
                return -1;
            for (uint32_t i = chunk; i < transfer; ++i)
                data[i] = 0;
            for (uint32_t i = 0; i < transfer; i += 4u)
                rel[1] += *(const uint32_t *)(data + i);
            uint32_t dma_size = (zero_end - p_vaddr - done) & ~15u;
            if (dma_size > transfer)
                dma_size = transfer;
            if (dma_size < chunk) {
                uint8_t *tail = (uint8_t *)(rel + 6);
                for (uint32_t i = dma_size; i < chunk; ++i)
                    tail[i - dma_size] = data[i];
            }
            if (dma_size && dma_one(data, p_vaddr + done, dma_size) < 0)
                return -2;
            done += chunk;
        }

        for (uint32_t i = 0; i < sizeof(page_buf); ++i)
            page_buf[i] = 0;
        uint32_t bss_addr = p_vaddr + rounded_filesz;
        uint32_t prefix_end = zero_end & ~15u;
        if (bss_addr > prefix_end)
            bss_addr = prefix_end;
        uint32_t bss_left = prefix_end - bss_addr;
        while (bss_left != 0) {
            uint32_t n = bss_left > sizeof(page_buf) ? sizeof(page_buf) : bss_left;
            if (dma_one(page_buf, bss_addr, n) < 0)
                return -2;
            bss_addr += n;
            bss_left -= n;
        }
        last_page = 0xffffffffu;
    }

    rel[0] = entry;
    rel[2] = segments[0].addr;
    rel[3] = load_count == 1 ? (segments[0].filesz + 15u) & ~15u :
             segments[load_count - 1u].addr + segments[load_count - 1u].memsz - rel[2];
    if (load_count == 1 && rel[3] > segments[0].memsz)
        rel[3] = segments[0].memsz;
    return 0;
}

static __attribute__((noinline)) uint32_t *ee_handoff_code(void) {
    uint32_t *code;
    __asm__ volatile (
        ".set push\n.set noreorder\n"
        "bal 1f\n"
        "nop\n"
        "0: .balign 16\n"
        "2:\n"
#include "ee_handoff_words.inc"
        "1: addiu %0,$ra,2b-0b\n"
        ".set pop\n"
        : "=r" (code) : : "ra");
    return code;
}

void * volatile g_shim __attribute__((used)) = (void *)ee_handoff_code;

static void boot_worker(void *arg) {
    uint32_t release[128] __attribute__((aligned(16)));
    uint8_t marker[512] __attribute__((aligned(16)));
    (void)arg;

    for (uint32_t i = 0; i < 12; ++i)
        release[i] = 0;

    /* Yield immediately via DelayThread so MCMAN returns to EE cleanly. */
    uint32_t tries = 0;
    while (tries < 1000u && !(sceSifGetMSFlag() & EE_PAYLOAD_BEACON_BIT)) {
        DelayThread(2000);
        ++tries;
    }
    if (!(sceSifGetMSFlag() & EE_PAYLOAD_BEACON_BIT))
        return;

#ifndef OPENGATE_NO_MMCE
    int mmce_result = mmce_open();
    int use_mmce = (mmce_result == 0);
    int loaded = (mmce_result == -2) ? -3 : load_elf(release);
    if (use_mmce)
        if (mmce_finish(loaded) < 0 && loaded >= 0)
            loaded = -3;

    /* Signal RP2040 deterministically to hand over to the normal card in
     * both MMCE and raw-fallback modes. */
    READ_RAW_PAGE(0, 0, OPENGATE_HANDOVER_PAGE, marker);
#else
    (void)marker;
    int loaded = load_elf(release);
#endif

    if (loaded < 0)
        return;
    if (dma_one(release, 0x01F001C0u, 48) < 0)
        return;

    if (og_reboot_fn)
        sceSifAddCmdHandler(EE_REBOOT_CID, (void *)og_reboot_fn, (void *)og_reboot_data);
    sceSifSetSMFlag(0x00008000u);
}

int _start(int argc, char *argv[]) {
    if (argc < 12 || !argv)
        return MODULE_NO_RESIDENT_END;
    const uint32_t *cfg = (const uint32_t *)argv;
    og_raw = cfg[0];
    og_reboot_fn = cfg[1];
    og_reboot_data = cfg[2];

    sceSifSetMSFlag(0x8FF00000u);

    iop_thread_t th;
    th.attr = TH_C;
    th.option = 0;
    th.thread = boot_worker;
    th.stacksize = 8192;
    th.priority = 126;

    int thid = CreateThread(&th);
    if (thid <= 0)
        return MODULE_NO_RESIDENT_END;
    if (StartThread(thid, 0) < 0) {
        if (DeleteThread(thid) < 0)
            return MODULE_RESIDENT_END;
        return MODULE_NO_RESIDENT_END;
    }
    return MODULE_RESIDENT_END;
}
