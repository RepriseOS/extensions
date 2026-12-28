/* SPDX-License-Identifier: GPL-3.0-only */

/* After disk mode the library loads again. An accessory that connects or
 * browses before the load ends reaches code that expects a library:
 * RemoteUI_Activate aborts in MediaArtworkProvider_Stop, a browse command reads
 * through a null library pointer, and the digital output of a car blocks the
 * UI task so the load never ends. The accessory's messages wait here until
 * disk mode is over. IAPIncoming_HandleMessage runs on the task of
 * IAPIncomingThread, and posts to its queue do not wait for it.
 *
 * Disk mode starts once every file on the disk is closed. An accessory closes
 * its file with a message, so nothing waits while IAPStorage_files holds one. A
 * browse command in that time still finds no library.
 *
 * Buttons of a remote on the dock serial port that were pressed during the wait
 * count as released. Their packets still go to Apple's handler, which gives the
 * place in the queue back. Data from USB goes on unchanged. */

#include "../fix.h"
#include "osos-2.0.5.h"

enum {
    WAIT_STEP_MS = 20,
    PORTS = sizeof IAPStorage_files / sizeof IAPStorage_files[0],
    FILES = sizeof IAPStorage_files[0] / sizeof IAPStorage_files[0][0],
};

_Static_assert(sizeof IAPStorage_files[0][0] == IAPStorageFile_bytes, "IAPStorageFile");

/* Packets from before the end of the last wait that are not handled yet. */
static uint32_t old_packets;

static int file_open(void)
{
    for (uint32_t port = 0; port < PORTS; port++)
        for (uint32_t file = 0; file < FILES; file++)
            if (RV_FIELD(IAPStorage_files[port][file], IAPStorageFile_file, void *))
                return 1;
    return 0;
}

static int must_wait(void)
{
    return App &&
           RV_FIELD(App, App_disk_mode_state, volatile uint8_t) != DiskModeState_Idle &&
           !file_open();
}

static void release_buttons(const void *body)
{
    if (RV_FIELD(body, ThreadMessageBody_id, uint32_t) != IAPIncomingMessage_Packet)
        return;
    const void *packet = *RV_FIELD(body, ThreadMessageBody_payload, void **);
    if (RV_FIELD(packet, IAPPacket_lingo, int8_t) != IAPLingoId_SimpleRemote)
        return;
    switch (RV_FIELD(packet, IAPPacket_command, uint16_t)) {
    case IAPSimpleRemoteCommand_ContextButtons:
    case IAPSimpleRemoteCommand_ImageButtons:
    case IAPSimpleRemoteCommand_VideoButtons:
    case IAPSimpleRemoteCommand_AudioButtons:
        break;
    default:
        return;
    }
    volatile uint8_t *buttons = RV_FIELD(packet, IAPPacket_payload, volatile uint8_t *);
    for (uint32_t i = RV_FIELD(packet, IAPPacket_payload_length, uint16_t); i--;)
        buttons[i] = 0;
}

static uint32_t on_message(void *thread, void *message, const void *next)
{
    if (must_wait()) {
        do
            Scheduler_YieldOrDelay(WAIT_STEP_MS);
        while (must_wait());
        /* A packet keeps its place until it is handled, so this counts the one
         * that waited here. Timers take no place. */
        old_packets = IAPIncoming_QueueSlots -
                      RV_FIELD(thread, IAPIncomingThread_free_slots, volatile uint32_t);
    }
    if (old_packets &&
        RV_FIELD(message, ThreadMessage_kind, uint8_t) == ThreadMessageKind_Body) {
        old_packets--;
        release_buttons(RV_FIELD(message, ThreadMessage_body, const void *));
    }
    return rv_hook_next(next, (uint32_t)thread, (uint32_t)message, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_IAPIncoming_HandleMessage_slot, on_message),
};

const struct fix accessory_wait = FIX(hooks);
