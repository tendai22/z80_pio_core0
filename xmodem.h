//
// xmodem.h
//
// XMODEM-CRC transfer service.
// Core1 only.
//

#ifndef XMODEM_H
#define XMODEM_H

#include <stddef.h>
#include <stdint.h>

//
// Transfer result.
//
typedef enum {
    XMODEM_OK = 0,
    XMODEM_ERR_PARAM,
    XMODEM_ERR_START_TIMEOUT,
    XMODEM_ERR_TX_TIMEOUT,
    XMODEM_ERR_RETRY_LIMIT,
    XMODEM_ERR_CANCELLED,
    XMODEM_ERR_SOURCE,
    XMODEM_ERR_PACKET
} xmodem_result_t;

//
// Transfer statistics.
//
// bytes and packets count acknowledged DATA only.
// retries counts retransmission attempts.
// crc32 covers acknowledged DATA only.
//
typedef struct {
    uint32_t bytes;
    uint32_t packets;
    uint32_t retries;
    uint32_t crc32;
    uint32_t elapsed_ms;
} xmodem_stats_t;

//
// Data source callback.
//
// Return a pointer to the requested DATA.
// The pointer must remain valid until packet
// construction is completed.
//
// Return NULL on error.
//
typedef const uint8_t *(*xmodem_read_func_t)(
    uint32_t offset,
    size_t length);

//
// Send DATA using XMODEM-CRC.
//
// size must be a nonzero multiple of 128.
// No padding is performed.
//
// Blocking, non-reentrant.
// No console output during transfer.
//
xmodem_result_t xmodem_send(
    uint32_t size,
    xmodem_read_func_t read_func,
    xmodem_stats_t *stats);

#endif // XMODEM_H
