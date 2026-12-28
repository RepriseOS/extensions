// SPDX-License-Identifier: GPL-3.0-only
/* The detect and SYN of a 2024 Audi A4 MIB3 head unit, as the core hands
 * them over: the payload of each report after its report id and link byte.
 * The bytes come from itstabish's ipod-car-mode (carmode/iap2_host_test.c
 * at ed7880b, GPL-2.0-or-later). The iPod echoes the detect, answers the SYN
 * with the car's own parameters and asks for the certificate once the car
 * acknowledges. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "link.h"
#include "protocol.h"
#include "session.h"

static const uint8_t detect[] = {0xff, 0x55, 0x02, 0x00, 0xee, 0x10};

static const uint8_t syn[] = {0xff, 0x5a, 0x00, 0x1a, 0x80, 0x02, 0x00, 0x00, 0x0b,
                              0x01, 0x05, 0x10, 0x00, 0x07, 0xd0, 0x00, 0x64, 0x1e,
                              0x03, 0x01, 0x00, 0x01, 0x02, 0x02, 0x01, 0x87};

static uint32_t random32(void *context)
{
    (void)context;
    return 0x12345678u;
}

/* The link's next frame, sent at once. */
static size_t take(struct iap2_link *link, uint8_t *out, size_t capacity)
{
    const uint8_t *frame = NULL;
    size_t bytes = 0;
    if (iap2_link_peek_tx(link, &frame, &bytes) != IAP2_STATUS_OK || !frame || !bytes)
        return 0;
    assert(bytes <= capacity);
    memcpy(out, frame, bytes);
    assert(iap2_link_finish_tx(link, true) == IAP2_STATUS_OK);
    return bytes;
}

int main(void)
{
    static struct iap2_link link;
    static struct iap2_session session;
    struct iap2_session_ops ops = {.random32 = random32};
    uint8_t out[1100];
    struct iap2_link_rx_result rx;

    assert(iap2_link_init(&link, 4096) == IAP2_STATUS_OK);
    iap2_session_init(&session, &link, &ops);

    assert(iap2_link_handle_probe(&link) == IAP2_STATUS_OK);
    assert(take(&link, out, sizeof out) == sizeof detect && !memcmp(out, detect, sizeof detect));
    printf("ok   detect echoed\n");

    memset(&rx, 0, sizeof rx);
    assert(iap2_link_receive_packet(&link, syn, sizeof syn, &rx) == IAP2_STATUS_OK);
    size_t n = take(&link, out, sizeof out);
    assert(n == sizeof syn);
    struct iap2_packet_view view;
    assert(iap2_decode_packet(out, n, &view) == IAP2_STATUS_OK);
    assert(view.header.control == (IAP2_CTL_SYN | IAP2_CTL_ACK));
    assert(view.header.ack == 0x02);
    assert(view.payload_len == 16 && !memcmp(view.payload, syn + 9, 16));
    printf("ok   SYN answered with the car's parameters\n");

    uint8_t ack[IAP2_HEADER_LEN];
    size_t ack_len = 0;
    assert(iap2_encode_packet(ack, sizeof ack, IAP2_CTL_ACK, 0x03, view.header.seq, 0, NULL, 0,
                              &ack_len) == IAP2_STATUS_OK);
    memset(&rx, 0, sizeof rx);
    assert(iap2_link_receive_packet(&link, ack, ack_len, &rx) == IAP2_STATUS_OK);
    assert(iap2_link_is_up(&link));
    iap2_session_tick(&session, 100);
    n = take(&link, out, sizeof out);
    assert(iap2_decode_packet(out, n, &view) == IAP2_STATUS_OK);
    assert(view.header.session == link.control_session);
    assert(view.payload_len >= 6 && view.payload[0] == 0x40 && view.payload[1] == 0x40);
    assert(view.payload[4] == 0xaa && view.payload[5] == 0x00);
    printf("ok   link up, certificate requested\n");
    printf("iAP2 Audi MIB3 tests passed\n");
    return 0;
}
