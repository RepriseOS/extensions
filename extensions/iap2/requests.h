/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef IAP2_REQUESTS_H
#define IAP2_REQUESTS_H

#include <stdint.h>
#include "rv_api.h"

/* The first USB requests a host sends on a plug, for the log of a host that
 * reaches no iAP, stalls in iAP2 or stays silent. A plug within five seconds
 * of the last continues its list. The requests show the descriptors it reads,
 * the configuration it picks and its vendor and class requests. Requests that
 * carry data to the iPod, such as iAP messages, stay out.
 *
 * The filters run on the USB task and add to a list on the heap while recording
 * is on. The UI task takes it. */

enum { REQUESTS = 48 };

struct request {
    uint32_t ms;      /* Clock_GetMicroseconds / 1000 */
    uint8_t setup[8]; /* the setup packet */
    uint8_t answered; /* 0 for a stalled request */
    uint8_t dated;
    uint32_t day_ms; /* the time of day, once requests_date ran */
};

struct request_list {
    uint32_t kept;
    struct request requests[REQUESTS];
};

void requests_init(rv_extension_handle self);

/* Filters for USB_DispatchControlRead_call and USB_DispatchNoDataRequest_call. */
uint32_t requests_on_read(void *usb, uint32_t *length, const void *next);
uint32_t requests_on_no_data(void *usb, const void *next);

void requests_record(int on);
void requests_clear(void);

/* The requests since requests_clear, those past REQUESTS included. */
uint32_t requests_count(void);
/* Request `index`; 0 past the last one kept. */
int requests_get(uint32_t index, struct request *out);
/* UI task: the requests, in a block the caller frees with rv_free, and
 * requests_count in *total. NULL when there are none or no memory held them. A
 * request that comes in later starts a new list. */
struct request_list *requests_take(uint32_t *total);

/* Gives the new requests their time of day. `now_ms` and `now_day_ms` are
 * both clocks, read at the same moment. The microsecond clock wraps after 71
 * minutes, so call it soon after a request came in. */
void requests_date(uint32_t now_ms, uint32_t now_day_ms);

/* A request as text without its time. */
void requests_format(const struct request *r, char *out, uint32_t capacity);

#endif
