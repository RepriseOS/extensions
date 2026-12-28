/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef IAP2_MEDIA_H
#define IAP2_MEDIA_H

#include "session.h"
#include "rv_api.h"

/* The media side of the session. The session's callbacks run on the
 * accessory task and leave requests for the UI task; media_poll serves them
 * with Apple's player and library and leaves the results for media_feed,
 * which hands them to the session on the accessory task. Each side copies
 * under rv_irq_save. */

struct media;

/* Accessory task: the media side of a new session, with the callbacks for it in
 * *ops. NULL without memory. */
struct media *media_open(rv_extension_handle self, struct iap2_session_ops *ops);

/* Accessory task, every tick before iap2_session_tick: the results media_poll
 * left. `connection` counts the HID connections. */
void media_feed(struct media *m, struct iap2_session *session, uint32_t connection);

/* UI task, every 50 ms while the poll of main.c runs. `active` while an iAP2
 * car is identified on `connection`; `ready` the session summary the
 * accessory task left; `playback` the rate of the digital audio playback, 0
 * while it is off; `rates` the set (rates.h) the playback keeps to. */
void media_poll(struct media *m, int active, uint32_t connection,
                const struct iap2_session_summary *summary, uint32_t playback, uint8_t rates);

/* Any task: drops the requests and results of a connection that ended. */
void media_disconnect(struct media *m);

/* UI task: the digital audio the car asked for. 1 with *rate set while it
 * wants audio. */
int media_audio_wanted(struct media *m, uint32_t *rate);

/* UI task, once the session has let go of `m`: frees it and its buffers. */
void media_free(struct media *m);

#endif
