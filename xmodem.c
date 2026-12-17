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

#include "crc32.h"
#include "vuart.h"
#include "xmodem.h"
#include "xmodem_packet.h"

//
// Transfer parameters.
//
#define XM_START_TIMEOUT_US 60000000u
#define XM_REPLY_TIMEOUT_US 10000000u
#define XM_TX_TIMEOUT_US 10000000u
#define XM_MAX_RETRIES 10u

#define XM_START_INTERVAL_US 3000000u
#define XM_RX_TIMEOUT_US 10000000u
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
    bool start_phase) {
    uint32_t start_us = time_us_32();
    bool can_pending = false;

    while ((uint32_t)(time_us_32() - start_us) < timeout_us) {

        if ((vuart_read_status() & USART_RXRDY) == 0u) {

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
    size_t length) {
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
static void xm_send_cancel(void) {
    static const uint8_t cancel[] = {
        XMODEM_CAN,
        XMODEM_CAN};
    bool ok = xm_send_bytes(cancel, sizeof(cancel));
    (void)ok;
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
    xmodem_stats_t *stats) {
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
// Shared TX/RX packet buffer.
// Core1 only. Non-reentrant.
//
static uint8_t packet[XMODEM_MAX_PACKET_SIZE];

//
// XMODEM-CRC sender.
//
xmodem_result_t xmodem_send(
    uint32_t size,
    xmodem_read_func_t read_func,
    xmodem_stats_t *stats) {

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

    stats->elapsed_ms = (uint32_t)((time_us_64() - start_us) / 1000u);

    return result;
}

//
// Receive one byte with a bounded wait.
//
static bool xm_receive_byte(
    uint8_t *data,
    uint32_t timeout_us) {
    uint32_t start_us = time_us_32();

    while ((uint32_t)(time_us_32() - start_us) < timeout_us) {

        if ((vuart_read_status() & USART_RXRDY) != 0u) {

            *data = vuart_read_data();

            return true;
        }

        tight_loop_contents();
    }

    return false;
}

//
// Send one control character.
//
static bool xm_send_control(uint8_t data) {
    bool ok = xm_send_bytes(&data, 1u);
    return ok;
}

//
// Receive the next packet/control character.
//
// Recognize two consecutive CAN characters.
// Ignore unrelated characters.
//
// The timeout is not extended by unrelated
// incoming characters.
//
static bool xm_receive_control(
    uint8_t *control,
    uint32_t timeout_us,
    bool *can_pending) {
    uint32_t start_us = time_us_32();

    while (true) {

        uint32_t elapsed_us =
            (uint32_t)(time_us_32() - start_us);

        if (elapsed_us >= timeout_us) {
            return false;
        }

        uint8_t data;

        if (!xm_receive_byte(
                &data,
                timeout_us - elapsed_us)) {

            return false;
        }

        if (data == XMODEM_CAN) {

            if (*can_pending) {

                *can_pending = false;
                *control = XMODEM_CAN;

                return true;
            }

            *can_pending = true;
            continue;
        }

        *can_pending = false;

        switch (data) {

        case XMODEM_SOH:
        case XMODEM_STX:
        case XMODEM_EOT:

            *control = data;
            return true;

        default:
            break;
        }
    }
}

//
// Request XMODEM-CRC transfer.
//
// Send 'C' periodically until the first
// packet/control character is received.
//
static xmodem_result_t xm_receive_start(
    uint8_t *control) {
    uint32_t start_us = time_us_32();

    bool can_pending = false;

    while (true) {

        uint32_t elapsed_us =
            (uint32_t)(time_us_32() - start_us);

        if (elapsed_us >= XM_START_TIMEOUT_US) {
            return XMODEM_ERR_START_TIMEOUT;
        }

        if (!xm_send_control(XMODEM_C)) {
            return XMODEM_ERR_TX_TIMEOUT;
        }

        elapsed_us =
            (uint32_t)(time_us_32() - start_us);

        if (elapsed_us >= XM_START_TIMEOUT_US) {
            return XMODEM_ERR_START_TIMEOUT;
        }

        uint32_t remaining_us =
            XM_START_TIMEOUT_US - elapsed_us;

        uint32_t wait_us =
            (remaining_us < XM_START_INTERVAL_US)
                ? remaining_us
                : XM_START_INTERVAL_US;

        if (xm_receive_control(
                control,
                wait_us,
                &can_pending)) {

            if (*control == XMODEM_CAN) {
                return XMODEM_ERR_CANCELLED;
            }

            return XMODEM_OK;
        }
    }
}

//
// Receive the remainder of a DATA packet.
//
// The first byte (SOH/STX) has already
// been received.
//
// Apply the RX timeout to each byte.
//
static bool xm_receive_packet(
    uint8_t type,
    size_t packet_length) {
    packet[0] = type;

    for (size_t i = 1u;
         i < packet_length;
         ++i) {

        if (!xm_receive_byte(
                &packet[i],
                XM_RX_TIMEOUT_US)) {
            return false;
        }
    }
    return true;
}

//
// Request retransmission.
//
// Limit consecutive retry events.
// Do not reset the retry count until a
// new DATA packet has been processed.
//
static xmodem_result_t xm_receive_retry(
    uint32_t *retry_count,
    xmodem_stats_t *stats,
    uint8_t response) {
    if (*retry_count >= XM_MAX_RETRIES) {
        return XMODEM_ERR_RETRY_LIMIT;
    }

    ++(*retry_count);
    ++stats->retries;

    if (!xm_send_control(response)) {
        return XMODEM_ERR_TX_TIMEOUT;
    }

    return XMODEM_OK;
}

//
// XMODEM-CRC receiver.
//
xmodem_result_t xmodem_receive(
    uint32_t max_size,
    xmodem_write_func_t write_func,
    xmodem_stats_t *stats) {
    if (stats == NULL) {
        return XMODEM_ERR_PARAM;
    }

    *stats = (xmodem_stats_t){0};

    if (write_func == NULL ||
        max_size == 0u ||
        (max_size % XMODEM_SOH_DATA_SIZE) != 0u) {

        return XMODEM_ERR_PARAM;
    }

    uint64_t start_us = time_us_64();
    uint32_t crc = crc32_init();
    uint8_t expected_no =
        XMODEM_FIRST_PACKET_NO;
    uint32_t retry_count = 0u;
    bool can_pending = false;
    uint8_t control;

    //
    // Request CRC-mode transfer.
    //
    xmodem_result_t result =
        xm_receive_start(&control);

    if (result != XMODEM_OK) {
        goto finish;
    }

    //
    // Receive DATA packets.
    //
    while (true) {
        if (control == XMODEM_CAN) {
            result = XMODEM_ERR_CANCELLED;
            goto finish;
        }

        //
        // End of transfer.
        //
        if (control == XMODEM_EOT) {

            if (stats->bytes == 0u) {

                result = XMODEM_ERR_SIZE;
                goto finish;
            }

            result = xm_send_control(XMODEM_ACK)
                         ? XMODEM_OK
                         : XMODEM_ERR_TX_TIMEOUT;

            goto finish;
        }

        //
        // Determine packet length.
        //
        size_t data_length =
            xmodem_packet_data_length(control);

        if (data_length == 0u) {

            result = XMODEM_ERR_PACKET;
            goto finish;
        }

        size_t packet_length =
            data_length + XMODEM_PACKET_OVERHEAD;

        //
        // Receive complete packet.
        //
        if (!xm_receive_packet(
                control,
                packet_length)) {

            result = XMODEM_ERR_RX_TIMEOUT;
            goto finish;
        }

        //
        // Validate header and CRC16.
        //
        xmodem_packet_info_t info;

        xmodem_packet_result_t packet_result =
            xmodem_packet_validate(
                packet,
                packet_length,
                &info);

        if (packet_result != XMODEM_PACKET_OK) {
            result = xm_receive_retry(
                &retry_count,
                stats,
                XMODEM_NAK);

            if (result != XMODEM_OK) {
                goto finish;
            }

        } else if (
            stats->packets != 0u &&
            info.packet_no ==
                xmodem_packet_prev_no(expected_no)) {

            //
            // Duplicate packet.
            // ACK without processing DATA again.
            //
            result = xm_receive_retry(
                &retry_count,
                stats,
                XMODEM_ACK);

            if (result != XMODEM_OK) {
                goto finish;
            }

        } else {

            //
            // Check sequence number.
            //
            if (info.packet_no != expected_no) {
                result = XMODEM_ERR_SEQUENCE;
                goto finish;
            }

            //
            // Check capacity before calling
            // the destination callback.
            //
            if (info.data_length >
                max_size - stats->bytes) {
                result = XMODEM_ERR_SIZE;
                goto finish;
            }

            //
            // Process validated new DATA.
            //
            if (!write_func(
                    stats->bytes,
                    info.data,
                    info.data_length)) {
                result = XMODEM_ERR_DESTINATION;
                goto finish;
            }

            //
            // DATA has been processed.
            //
            crc = crc32_update(
                crc,
                info.data,
                info.data_length);

            stats->bytes +=
                (uint32_t)info.data_length;

            ++stats->packets;

            expected_no =
                xmodem_packet_next_no(expected_no);

            retry_count = 0u;

            //
            // Acknowledge only after successful
            // destination processing.
            //
            if (!xm_send_control(XMODEM_ACK)) {

                result = XMODEM_ERR_TX_TIMEOUT;
                goto finish;
            }
        }

        //
        // Wait for the next packet or EOT.
        //
        while (!xm_receive_control(
            &control,
            XM_REPLY_TIMEOUT_US,
            &can_pending)) {
            can_pending = false;

            result = xm_receive_retry(
                &retry_count,
                stats,
                XMODEM_NAK);

            if (result != XMODEM_OK) {
                goto finish;
            }
        }
    }

finish:

    //
    // Best-effort cancellation.
    //
    if (result != XMODEM_OK &&
        result != XMODEM_ERR_CANCELLED &&
        result != XMODEM_ERR_START_TIMEOUT) {

        xm_send_cancel();
    }

    stats->crc32 = crc32_finish(crc);

    stats->elapsed_ms = (uint32_t)((time_us_64() - start_us) / 1000u);

    return result;
}
