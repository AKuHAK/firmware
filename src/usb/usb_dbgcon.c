#include "usb_dbgcon.h"

#include "hardware/sync.h"
#include "tusb.h"

dbgcon_t dbgcon;

void usb_dbgcon_task(void) {
    if (!tud_inited() || !tud_ready()) {
        dbgcon.host_open = false;
        return;
    }

    bool open = tud_cdc_n_connected(DBGCON_ITF);
    dbgcon.host_open = open;

    /* PS2 -> host. Without a terminal the bytes stay in the ring (the card
     * side drops new ones once it is full), so the start of a boot log is
     * still there when a terminal is opened. */
    if (open) {
        uint32_t t = dbgcon.tx_tail;
        uint32_t h = dbgcon.tx_head;
        __dmb();
        while (h != t) {
            uint32_t idx = t & (DBGCON_TX_SIZE - 1);
            uint32_t n = h - t;
            if (n > DBGCON_TX_SIZE - idx)
                n = DBGCON_TX_SIZE - idx;
            uint32_t room = tud_cdc_n_write_available(DBGCON_ITF);
            if (n > room)
                n = room;
            if (n == 0)
                break;
            n = tud_cdc_n_write(DBGCON_ITF, &dbgcon.tx[idx], n);
            if (n == 0)
                break;
            t += n;
        }
        tud_cdc_n_write_flush(DBGCON_ITF);
        __dmb();
        dbgcon.tx_tail = t;
    }

    /* host -> PS2 */
    while (tud_cdc_n_available(DBGCON_ITF)) {
        uint32_t h = dbgcon.rx_head;
        uint32_t space = DBGCON_RX_SIZE - (h - dbgcon.rx_tail);
        uint32_t idx = h & (DBGCON_RX_SIZE - 1);
        uint32_t n = DBGCON_RX_SIZE - idx;
        if (n > space)
            n = space;
        if (n == 0)
            break;
        n = tud_cdc_n_read(DBGCON_ITF, &dbgcon.rx[idx], n);
        if (n == 0)
            break;
        __dmb();
        dbgcon.rx_head = h + n;
    }
}
