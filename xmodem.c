//
// xmodem.c
//
// XMODEM-CRC transfer service.
// Core1 only.
//

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pico/stdlib.h"

#include "vuart.h"
#include "crc32.h"
#include "xmodem_packet.h"
#include "xmodem.h"

//
// Transfer parameters.
//
#define XM_START_TIMEOUT_US  60000000u
#define XM_REPLY_TIMEOUT_US  10000000u
#define XM_TX_TIMEOUT_US     10000000u
#define XM_MAX_RETRIES       10u

//
// Internal receive events.
//
typedef enum {
    XM_EVENT_TIMEOUT = 0,
    XM_EVENT_START,
    XM_EVENT_ACK,
    XM_EVENT_NAK,
    XM_EVENT_CANCEL
} xm_event_t;

//
// Wait for a control character.
//
// Ignore unrelated characters.
// Two consecutive CAN characters cancel
// the transfer.
//
// The timeout is not extended by incoming
// unrelated characters.
//
static xm_event_t xm_wait_event(
    uint32_t timeout_us,
    bool start_phase)
{
    uint32_t start_us = time_us_32();
    bool can_pending = false;

    while ((uint32_t)(time_us_32() - start_us)
            < timeout_us) {

        if ((vuart_read_status() & USART_RXRDY)
                == 0u) {

            tight_loop_contents();
            continue;
        }

        uint8_t data = vuart_read_data();

        if (data == XMODEM_CAN) {

            if (can_pending) {
                return XM_EVENT_CANCEL;
            }

            can_pending = true;
            continue;
        }

        can_pending = false;

        if (start_phase) {

            if (data == XMODEM_C) {
                return XM_EVENT_START;
            }

        } else {

            if (data == XMODEM_ACK) {
                return XM_EVENT_ACK;
            }

            if (data == XMODEM_NAK) {
                return XM_EVENT_NAK;
            }
        }
    }

    return XM_EVENT_TIMEOUT;
}

//
// Send a byte sequence.
//
// Each byte has a bounded transmit wait.
// Wait for Core0 to consume the final
// transmit request before returning.
//
static bool xm_send_bytes(
    const uint8_t *data,
    size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        if (!vuart_putch_timeout(
                data[i],
                XM_TX_TIMEOUT_US)) {

            return false;
        }
    }

    return vuart_wait_tx_idle(
        XM_TX_TIMEOUT_US);
}

//
// Best-effort cancellation.
//
// Send two CAN characters with bounded waits.
// Preserve the original transfer error.
// Do not modify shared USART registers.
//
static void xm_send_cancel(void)
{
    static const uint8_t cancel[] = {
        XMODEM_CAN,
        XMODEM_CAN
    };

    (void)xm_send_bytes(
        cancel,
        sizeof(cancel));
}

//
// Send a packet or EOT and wait for ACK.
//
// Retransmit the same byte sequence on
// NAK or timeout.
//
static xmodem_result_t xm_send_with_retry(
    const uint8_t *data,
    size_t length,
    xmodem_stats_t *stats)
{
    for (uint32_t attempt = 0u;
         attempt <= XM_MAX_RETRIES;
         ++attempt) {

        if (attempt != 0u) {
            ++stats->retries;
        }

        if (!xm_send_bytes(data, length)) {
            return XMODEM_ERR_TX_TIMEOUT;
        }

        xm_event_t event = xm_wait_event(
            XM_REPLY_TIMEOUT_US,
            false);

        switch (event) {

        case XM_EVENT_ACK:
            return XMODEM_OK;

        case XM_EVENT_CANCEL:
            return XMODEM_ERR_CANCELLED;

        default:
            //
            // NAK or timeout: retransmit.
            //
            break;
        }
    }

    return XMODEM_ERR_RETRY_LIMIT;
}

//
// XMODEM-CRC sender.
//
xmodem_result_t xmodem_send(
    uint32_t size,
    xmodem_read_func_t read_func,
    xmodem_stats_t *stats)
{
    static uint8_t packet[XMODEM_MAX_PACKET_SIZE];

    if (stats == NULL) {
        return XMODEM_ERR_PARAM;
    }

    *stats = (xmodem_stats_t){0};

    if (read_func == NULL ||
        size == 0u ||
        (size % XMODEM_SOH_DATA_SIZE) != 0u) {

        return XMODEM_ERR_PARAM;
    }

    uint64_t start_us = time_us_64();

    uint32_t crc = crc32_init();

    uint8_t packet_no = XMODEM_FIRST_PACKET_NO;

    xmodem_result_t result = XMODEM_OK;

    //
    // Wait for receiver's CRC-mode request.
    //
    xm_event_t event = xm_wait_event(
        XM_START_TIMEOUT_US,
        true);

    if (event == XM_EVENT_CANCEL) {

        result = XMODEM_ERR_CANCELLED;
        goto finish;
    }

    if (event != XM_EVENT_START) {

        result = XMODEM_ERR_START_TIMEOUT;
        goto finish;
    }

    //
    // Send DATA packets.
    //
    while (stats->bytes < size) {

        uint32_t remaining =
            size - stats->bytes;

        size_t data_length =
            (remaining >= XMODEM_STX_DATA_SIZE)
                ? XMODEM_STX_DATA_SIZE
                : XMODEM_SOH_DATA_SIZE;

        //
        // Obtain DATA from the caller.
        //
        const uint8_t *data = read_func(
            stats->bytes,
            data_length);

        if (data == NULL) {

            result = XMODEM_ERR_SOURCE;
            goto finish;
        }

        //
        // Construct packet once.
        //
        size_t packet_length;

        xmodem_packet_result_t packet_result =
            xmodem_packet_build(
                packet,
                sizeof(packet),
                packet_no,
                data,
                data_length,
                &packet_length);

        if (packet_result != XMODEM_PACKET_OK) {

            result = XMODEM_ERR_PACKET;
            goto finish;
        }

        //
        // Send and retry without rebuilding.
        //
        result = xm_send_with_retry(
            packet,
            packet_length,
            stats);

        if (result != XMODEM_OK) {
            goto finish;
        }

        //
        // ACK received.
        //
        // Calculate CRC32 from the packet buffer,
        // not from the source buffer.
        //
        crc = crc32_update(
            crc,
            &packet[XMODEM_HEADER_SIZE],
            data_length);

        stats->bytes += (uint32_t)data_length;
        ++stats->packets;

        packet_no =
            xmodem_packet_next_no(packet_no);
    }

    //
    // End of transfer.
    //
    {
        const uint8_t eot = XMODEM_EOT;

        result = xm_send_with_retry(
            &eot,
            1u,
            stats);
    }

finish:

    //
    // Abnormal termination.
    //
    if (result != XMODEM_OK &&
        result != XMODEM_ERR_CANCELLED &&
        result != XMODEM_ERR_START_TIMEOUT) {

        xm_send_cancel();
    }

    stats->crc32 = crc32_finish(crc);

    stats->elapsed_ms = (uint32_t)(
        (time_us_64() - start_us) / 1000u);

    return result;
}
