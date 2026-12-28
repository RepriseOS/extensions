/* SPDX-License-Identifier: GPL-3.0-only */

/* When a message from an accessory reaches Apple's handler, and with which
 * buttons. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rv_api.h"

/* A host pointer takes eight bytes. Every field moves to twice its offset, so
 * a pointer does not cover the field behind it. */
#undef RV_FIELD
#define RV_FIELD(base, offset, type) (*(type *)((uint8_t *)(base) + 2 * (offset)))

#include "fixes/accessory_wait.c"

void *App;
uint8_t IAPStorage_files[3][16][0x210];
static _Alignas(8) uint8_t app[2 * App_disk_mode_state + 1];
static _Alignas(8) uint8_t thread[2 * IAPIncomingThread_free_slots + 4];
static _Alignas(8) uint8_t message[2 * ThreadMessage_bytes];
static _Alignas(8) uint8_t body[2 * ThreadMessageBody_bytes];
static _Alignas(8) uint8_t packet[2 * IAPPacket_bytes];
static void *packet_pointer = packet;
static uint8_t buttons[4];
static int waits, handled, queued_meanwhile, next_token;

#define DISK_MODE RV_FIELD(app, App_disk_mode_state, uint8_t)
#define FREE_SLOTS RV_FIELD(thread, IAPIncomingThread_free_slots, uint32_t)

/* Disk mode ends during the third wait. */
void Scheduler_YieldOrDelay(uint32_t delay)
{
    assert(delay && !handled);
    if (++waits == 3) {
        DISK_MODE = DiskModeState_Idle;
        FREE_SLOTS -= queued_meanwhile;
    }
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    assert(next == &next_token && a == (uint32_t)(uintptr_t)thread);
    assert(b == (uint32_t)(uintptr_t)message && !c && !d && !e && !f);
    if (RV_FIELD(message, ThreadMessage_kind, uint8_t) == ThreadMessageKind_Body)
        FREE_SLOTS += 1;
    handled++;
    return 7;
}

/* Sends a message and tells whether a pressed button arrives. */
static int arrives(int kind, int lingo, int command, int want_waits)
{
    waits = handled = 0;
    RV_FIELD(message, ThreadMessage_kind, uint8_t) = kind;
    RV_FIELD(packet, IAPPacket_lingo, int8_t) = lingo;
    RV_FIELD(packet, IAPPacket_command, uint16_t) = command;
    memset(buttons, 1, sizeof buttons);
    assert(on_message(thread, message, &next_token) == 7);
    assert(waits == want_waits && handled == 1);
    for (unsigned i = 1; i < sizeof buttons; i++)
        assert(buttons[i] == buttons[0]);
    return buttons[0];
}

static int press(int want_waits)
{
    return arrives(ThreadMessageKind_Body, IAPLingoId_SimpleRemote,
                   IAPSimpleRemoteCommand_ContextButtons, want_waits);
}

int main(void)
{
    enum { BODY = ThreadMessageKind_Body, TIMER = ThreadMessageKind_Timer };

    RV_FIELD(message, ThreadMessage_body, void *) = body;
    RV_FIELD(body, ThreadMessageBody_id, uint32_t) = IAPIncomingMessage_Packet;
    RV_FIELD(body, ThreadMessageBody_payload, void **) = &packet_pointer;
    RV_FIELD(packet, IAPPacket_payload, void *) = buttons;
    RV_FIELD(packet, IAPPacket_payload_length, uint16_t) = sizeof buttons;

    /* Before the app starts. */
    FREE_SLOTS = IAPIncoming_QueueSlots - 1;
    assert(press(0));
    App = app;
    static const uint8_t away[] = {DiskModeState_Requested, DiskModeState_Waiting,
                                   DiskModeState_Entering, DiskModeState_Active,
                                   DiskModeState_Reloading};
    for (unsigned i = 0; i < sizeof away; i++) {
        /* A press waits and is released, and so are two that queue behind it. */
        DISK_MODE = away[i];
        FREE_SLOTS = IAPIncoming_QueueSlots - 1;
        queued_meanwhile = 2;
        assert(!press(3));
        assert(!press(0));
        assert(!press(0));
        FREE_SLOTS -= 1;
        assert(press(0)); /* a new press */
        assert(FREE_SLOTS == IAPIncoming_QueueSlots);
    }

    /* A timer waits too. It takes no place, so one press behind it is old. */
    DISK_MODE = DiskModeState_Reloading;
    queued_meanwhile = 1;
    arrives(TIMER, 0, 0, 3);
    arrives(TIMER, 0, 0, 0);
    assert(!press(0));
    FREE_SLOTS -= 1;
    assert(press(0));

    /* Every command with buttons is released. */
    static const uint8_t commands[] = {
        IAPSimpleRemoteCommand_ContextButtons, IAPSimpleRemoteCommand_ImageButtons,
        IAPSimpleRemoteCommand_VideoButtons, IAPSimpleRemoteCommand_AudioButtons};
    for (unsigned i = 0; i < sizeof commands; i++) {
        DISK_MODE = DiskModeState_Reloading;
        FREE_SLOTS = IAPIncoming_QueueSlots - 1;
        queued_meanwhile = 0;
        assert(!arrives(BODY, IAPLingoId_SimpleRemote, commands[i], 3));
    }

    /* A second wait counts the queue anew: two of three old packets are left,
     * and none come in. */
    DISK_MODE = DiskModeState_Reloading;
    FREE_SLOTS = IAPIncoming_QueueSlots - 1;
    queued_meanwhile = 2;
    assert(!press(3));
    DISK_MODE = DiskModeState_Reloading;
    queued_meanwhile = 0;
    assert(!press(3));
    assert(!press(0));
    FREE_SLOTS -= 1;
    assert(press(0));

    /* Data from USB is no packet yet. */
    DISK_MODE = DiskModeState_Reloading;
    FREE_SLOTS = IAPIncoming_QueueSlots - 1;
    RV_FIELD(body, ThreadMessageBody_id, uint32_t) = IAPIncomingMessage_Data;
    assert(press(3));
    RV_FIELD(body, ThreadMessageBody_id, uint32_t) = IAPIncomingMessage_Packet;

    /* Other packets keep their payload. */
    DISK_MODE = DiskModeState_Reloading;
    FREE_SLOTS = IAPIncoming_QueueSlots - 1;
    queued_meanwhile = 1;
    assert(arrives(BODY, IAPLingoId_Storage, 0, 3));
    assert(arrives(BODY, IAPLingoId_SimpleRemote, 1, 0));

    /* Nothing waits while an accessory has a file open. */
    DISK_MODE = DiskModeState_Entering;
    FREE_SLOTS = IAPIncoming_QueueSlots - 1;
    RV_FIELD(IAPStorage_files[2][15], IAPStorageFile_file, void *) = app;
    assert(arrives(BODY, IAPLingoId_Storage, 0, 0));
    RV_FIELD(IAPStorage_files[2][15], IAPStorageFile_file, void *) = NULL;
    FREE_SLOTS = IAPIncoming_QueueSlots - 1;
    queued_meanwhile = 0;
    assert(!press(3)); /* the file is closed */
    puts("accessory wait: ok");
    return 0;
}
