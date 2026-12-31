/* SPDX-License-Identifier: GPL-3.0-only */

/* What USB Audio In offers other extensions through rv_extension_service. */

#ifndef USB_AUDIO_IN_SERVICE_H
#define USB_AUDIO_IN_SERVICE_H

#define USB_AUDIO_IN_ID "usb-audio-in"

struct usb_audio_in_service {
    /* While `on`, a computer that asks gets the disk, whatever Settings >
     * Computer says. Turning it on closes the question and ends USB Audio.
     * Turn it off once the iPod has its disk. UI task. */
    void (*prefer_disk)(int on);
};

#endif
