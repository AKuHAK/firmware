#pragma once

/*
 * PS2 debug console: bytes the PS2 sends with MMCEMAN_DBG_IO go out on a
 * second CDC port ("PS2 Console"), and what the host types there is handed
 * back to the PS2 on its next MMCEMAN_DBG_IO.
 *
 * Two single-producer/single-consumer rings shared between the cores:
 *   tx: core1 (card emulation) -> core0 (TinyUSB)
 *   rx: core0 (TinyUSB) -> core1
 * The card side only touches memory, so it keeps the SIO2 timing.
 */

#include <stdbool.h>
#include <stdint.h>

#define DBGCON_ITF       1      /* CDC instance; 0 is the firmware's stdio */
#define DBGCON_TX_SIZE   8192u  /* power of two */
#define DBGCON_RX_SIZE   1024u  /* power of two */

typedef struct {
    uint8_t tx[DBGCON_TX_SIZE];
    uint8_t rx[DBGCON_RX_SIZE];
    volatile uint32_t tx_head;  /* core1 */
    volatile uint32_t tx_tail;  /* core0 */
    volatile uint32_t rx_head;  /* core0 */
    volatile uint32_t rx_tail;  /* core1 */
    volatile uint32_t tx_dropped;
    volatile bool host_open;    /* a terminal holds DTR on the port */
} dbgcon_t;

extern dbgcon_t dbgcon;

/* core0: move data between the rings and the CDC port */
void usb_dbgcon_task(void);
