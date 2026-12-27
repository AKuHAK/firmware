/* Read-only MMCE protocol adapter.
 * Dynamically resolves XSIO2MAN (>= 0x102) exports 24..26 from LOADCORE's
 * live library table; no hardcoded ROM addresses or ROMVER table needed.
 */
#include <loadcore.h>
#include <sio2man.h>
#include "mmce_transport.h"

#define MMCE_CHUNK 16384u

static void (*rom_sio2_mc_init)(void);
static void (*rom_sio2_reset)(void);
static uint8_t mmce_cache[MMCE_CHUNK] __attribute__((aligned(64)));
static uint32_t mmce_length, mmce_position, mmce_cache_base, mmce_cache_size;
static int mmce_fd, mmce_active;

static int mmce_resolve_sio2man(void) {
    iop_library_t *lib = GetLibraryEntryTable();
    while (lib) {
        const uint8_t *n = (const uint8_t *)lib->name;
        if (n[0] == 's' && n[1] == 'i' && n[2] == 'o' && n[3] == '2' &&
            n[4] == 'm' && n[5] == 'a' && n[6] == 'n' && n[7] == 0 &&
            lib->version >= 0x102) {
            void **exp = (void **)lib->exports;
            if (exp[24] && exp[25] && exp[26]) {
                rom_sio2_mc_init = (void (*)(void))exp[24];
                rom_sio2_reset = (void (*)(void))exp[26];
                return 1;
            }
        }
        lib = lib->prev;
    }
    return 0;
}

static void mmce_td_init(sio2_transfer_data_t *td) {
    uint32_t *p = (uint32_t *)td;
    for (uint32_t i = 0; i < sizeof(*td) / 4u; ++i)
        p[i] = 0;
    /* Physical slot 1 is SIO2 port 2 */
    td->port_ctrl1[2] = 0xff020005u;
    td->port_ctrl2[2] = 0x0005ffffu;
}

static int mmce_pio(uint8_t *tx, uint32_t nt, uint8_t *rx, uint32_t nr) {
    sio2_transfer_data_t td;
    mmce_td_init(&td);
    td.regdata[0] = 2u | 0x40u | (nt << 8) | (nr << 18);
    td.in_size = nt;
    td.out_size = nr;
    td.in = tx;
    td.out = rx;
    for (uint32_t i = 0; i < nr; ++i)
        rx[i] = 0;
    int result = mmce_transfer(&td);
    return (result == 1 && !(td.stat6c & 0x8000u)) ? 0 : -1;
}

static int mmce_seek(uint32_t offset, uint8_t whence) {
    uint8_t tx[9] = {0x8b, 0x44, 0xff, 0, 0, 0, 0, 0, 0}, rx[14];
    tx[3] = (uint8_t)mmce_fd;
    tx[4] = offset >> 24;
    tx[5] = offset >> 16;
    tx[6] = offset >> 8;
    tx[7] = offset;
    tx[8] = whence;
    rom_sio2_mc_init();
    int result = mmce_pio(tx, 9, rx, 14);
    rom_sio2_reset();
    if (result < 0 || rx[1] != 0xaa)
        return -1;
    uint32_t pos = ((uint32_t)rx[9] << 24) | ((uint32_t)rx[10] << 16) |
                   ((uint32_t)rx[11] << 8) | rx[12];
    if (pos > 0x7fffffffu)
        return -1;
    mmce_position = pos;
    return (int)pos;
}

static int mmce_close(void) {
    uint8_t tx[6] = {0x8b, 0x41, 0xff, 0, 0xff, 0xff}, rx[6];
    tx[3] = (uint8_t)mmce_fd;
    rom_sio2_mc_init();
    int result = mmce_pio(tx, 6, rx, 6);
    rom_sio2_reset();
    mmce_active = 0;
    return (result < 0 || rx[1] != 0xaa || rx[4] != 0) ? -1 : 0;
}

static int mmce_read(uint8_t *buffer, uint32_t size) {
    uint8_t tx[10] = {0x8b, 0x42, 0xff, 0, 0, 0, 0, 0, 0, 0xff}, rx[10];
    if (!size || size > MMCE_CHUNK || ((uint32_t)buffer & 3u))
        return -1;
    tx[4] = (uint8_t)mmce_fd;
    tx[5] = size >> 24;
    tx[6] = size >> 16;
    tx[7] = size >> 8;
    tx[8] = size;
    rom_sio2_mc_init();
    int result = mmce_pio(tx, 10, rx, 10);
    if (result < 0 || rx[1] != 0xaa || rx[9] != 0) {
        result = -1;
        goto read_done;
    }
    for (uint32_t done = 0; done < size;) {
        sio2_transfer_data_t td;
        mmce_td_init(&td);
        uint32_t elements = (size - done) / 256u;
        if (elements > 16u)
            elements = 16u;
        if (elements) {
            for (uint32_t i = 0; i < elements; ++i)
                td.regdata[i] = 2u | 0x40u | 0x20u | (256u << 18);
            td.out_dma.addr = buffer + done;
            td.out_dma.size = 64;
            td.out_dma.count = elements;
            done += elements * 256u;
        } else {
            uint32_t n = size - done;
            td.regdata[0] = 2u | 0x40u | (n << 18);
            td.out_size = n;
            td.out = buffer + done;
            done += n;
        }
        if (mmce_transfer(&td) != 1 || (td.stat6c & 0x8000u)) {
            result = -1;
            goto read_done;
        }
    }
    result = mmce_pio(tx, 0, rx, 6);
    if (result == 0) {
        uint32_t received = ((uint32_t)rx[1] << 24) | ((uint32_t)rx[2] << 16) |
                            ((uint32_t)rx[3] << 8) | rx[4];
        if (received != size)
            result = -1;
    }
read_done:
    rom_sio2_reset();
    return result;
}

static int mmce_open(void) {
    uint8_t tx[5] = {0x8b, 0x40, 0xff, 0, 0xff}, rx[3];
    static uint8_t name[] = "/BOOT/BOOT.ELF";
    mmce_active = 0;
    mmce_cache_size = 0;
    if (!mmce_resolve_sio2man())
        return -1;
    rom_sio2_mc_init();
    int result = mmce_pio(tx, 5, rx, 2);
    if (result == 0 && rx[1] == 0xaa) {
        result = mmce_pio(name, sizeof(name), rx, 0);
        if (result == 0) {
            result = mmce_pio(tx, 0, rx, 3);
            if (result == 0 && rx[1] != 0xff) {
                mmce_fd = rx[1];
                mmce_active = 1;
            }
        }
    }
    rom_sio2_reset();
    if (!mmce_active)
        return -1;
    int length = mmce_seek(0, 2);
    if (length < 52 || (uint32_t)length > (29u * 1024u * 1024u) || mmce_seek(0, 0) != 0) {
        mmce_close();
        return -2;
    }
    mmce_length = (uint32_t)length;
    return 0;
}

static int mmce_read_page(uint32_t page, uint8_t *buffer) {
    uint32_t pos = page * 512u;
    if (page >= (29u * 1024u * 1024u) / 512u || pos >= mmce_length)
        return -1;
    if (!mmce_cache_size || pos < mmce_cache_base || pos >= mmce_cache_base + mmce_cache_size) {
        uint32_t base = pos & ~(MMCE_CHUNK - 1u);
        uint32_t size = mmce_length - base;
        if (size > MMCE_CHUNK)
            size = MMCE_CHUNK;
        mmce_cache_size = 0;
        if (mmce_position != base && mmce_seek(base, 0) != (int)base)
            return -1;
        if (mmce_read(mmce_cache, size) < 0)
            return -1;
        mmce_position = base + size;
        mmce_cache_base = base;
        mmce_cache_size = size;
    }
    uint32_t left = mmce_length - pos;
    if (left > 512u)
        left = 512u;
    for (uint32_t i = 0; i < 512u; ++i)
        buffer[i] = (i < left) ? mmce_cache[pos - mmce_cache_base + i] : 0;
    return 0;
}

static int mmce_finish(int loaded) {
    int result = 0;
    if (loaded >= 0 && mmce_position != mmce_length) {
        if (mmce_seek(mmce_length - 1u, 0) < 0 || mmce_read(mmce_cache, 1) < 0)
            result = -1;
    }
    if (mmce_close() < 0)
        result = -1;
    return result;
}
