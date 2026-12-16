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
#include <stdbool.h>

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
    XMODEM_ERR_PACKET,
    // Receiver errors.
    XMODEM_ERR_RX_TIMEOUT,
    XMODEM_ERR_SEQUENCE,
    XMODEM_ERR_SIZE,
    XMODEM_ERR_DESTINATION
} xmodem_result_t;

//
// Transfer statistics.
//
// Sender:
//   bytes, packets and crc32 cover
//   acknowledged DATA only.
//   retries counts retransmission attempts.
//
// Receiver:
//   bytes, packets and crc32 cover
//   successfully processed new DATA only.
//   retries counts retransmission requests
//   and duplicate packets.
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

//
// Data destination callback.
//
// Process a validated new DATA packet.
// Return true on success.
// Return false to abort the transfer.
//
// data points into the internal packet buffer.
// The pointer is valid only during the callback.
//
// Duplicate packets are not passed to this
// callback.
//
typedef bool (*xmodem_write_func_t)(
    uint32_t offset,
    const uint8_t *data,
    size_t length);

//
// Receive DATA using XMODEM-CRC.
//
// max_size must be a nonzero multiple of 128.
// Received DATA must not exceed max_size.
// No padding removal is performed.
//
// Blocking, non-reentrant.
// No console output during transfer.
//
xmodem_result_t xmodem_receive(
    uint32_t max_size,
    xmodem_write_func_t write_func,
    xmodem_stats_t *stats);

//
// Temporary XMODEM receive trace.
//
#define XM_RX_TRACE 1

#if XM_RX_TRACE

void xmodem_trace_dump(void);

#endif //XM_RX_TRACE 1

#endif // XMODEM_H
