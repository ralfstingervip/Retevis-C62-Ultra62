/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Memory mode with the real UI state machine on a zone of saved channels:
 * only an edit of a channel is written to it, never a change of mode or
 * what the tools tune to.
 */

#include <catch2/catch_test_macros.hpp>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vector>

extern "C" {
#include "core/chedits.h"
#include "core/event.h"
#include "core/input.h"
#include "core/memch.h"
#include "core/state.h"
#include "core/ui.h"
#include "protocols/YSF/YsfStatus.h"
#include "ui/ui_default.h"
}

static const uint32_t HZ = 439125000;
static const uint8_t slotMode[] = { OPMODE_FM, OPMODE_YSF, OPMODE_DMR,
                                    OPMODE_P25, OPMODE_NXDN };
#define SLOTS (sizeof(slotMode) / sizeof(slotMode[0]))
/* Zone 2, its first slot */
#define FIRST MEMCH_ZONE_SLOTS

static std::vector<uint8_t> image(void)
{
    /* What is pending after an edit is written now, not in 5 s */
    chedits_flush();
    std::vector<uint8_t> v(0x30000);
    REQUIRE(memch_flashRead(0, v.data(), v.size()) == 0);
    return v;
}

static void event(uint32_t value, uint8_t type = EVENT_KBD)
{
    bool sync = false;
    ui_pushEvent(type, value);
    // Also the one ui_requestMode() pushed, if any
    for (int i = 0; i < 3; i++)
        ui_updateFSM(&sync);
}

static void press(uint32_t keys, bool longPress = false)
{
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = keys;
    event(msg.value);
    if (longPress) {
        msg.long_press = true;
        event(msg.value);
    }
    event(0);
    event(0, EVENT_STATUS);
}

static void toMode(uint8_t mode)
{
    REQUIRE(ui_requestMode(mode));
    event(0, EVENT_STATUS);
    event(0, EVENT_STATUS);
    REQUIRE(state.channel.mode == mode);
}

/* A zone with a channel of five modes on one frequency, on this slot */
static void start(size_t slot)
{
    static bool ready = false;
    if (!ready) {
        /* zones.bin is in the working directory */
        char dir[] = "/tmp/memory_modeXXXXXX";
        REQUIRE(mkdtemp(dir) != NULL);
        REQUIRE(chdir(dir) == 0);
        memch_init();
        REQUIRE(memch_setZone(1) == 0);
        ready = true;
    }
    for (size_t i = 0; i < SLOTS; i++) {
        channel_t ch;
        memset(&ch, 0, sizeof(ch));
        ch.mode = slotMode[i];
        ch.bandwidth = (i == 0) ? BW_25 : BW_12_5;
        ch.power = 1000;
        ch.rx_frequency = HZ;
        ch.tx_frequency = HZ - 7600000;
        strcpy(ch.name, "Slot");
        REQUIRE(memch_save((uint16_t)(FIRST + i), &ch) == 0);
    }

    state.settings = default_settings;
    state.settings.memChannel = (uint16_t)(slot + 1);
    memset(&state.channel, 0, sizeof(state.channel));
    state.channel.mode = OPMODE_FM;
    state.channel.power = 1000;
    state.channel.rx_frequency = state.channel.tx_frequency = 145500000;
    state.txDisable = false;
    ui_init();
    state.charge = 100;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.mode == slotMode[slot]);
}

/* The menu entry of a settings screen, reached as with the keys */
static void settings(uint8_t screen, int row)
{
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == MENU_TOP);
    state.ui_screen = screen;
    for (int i = 0; i < row; i++)
        press(KEY_DOWN);
}

TEST_CASE("Changing the mode writes no saved channel", "[ui][memch]")
{
    uint8_t modes[16];
    uint8_t n = ui_modesBuiltIn(modes, sizeof(modes));
    REQUIRE(n >= 7);

    for (size_t slot = 0; slot < SLOTS; slot++)
        for (int dir = -1; dir <= 1; dir += 2) {
            start(slot);
            std::vector<uint8_t> before = image();
            int at = 0;
            while (modes[at] != slotMode[slot])
                at++;
            for (int i = 0; i < 2 * n; i++) {
                at = (at + dir + n) % n;
                INFO("slot " << slot << " to mode " << int(modes[at]));
                toMode(modes[at]);
                /* A menu opened, its screens keep the main one in mind */
                press(KEY_ENTER);
                REQUIRE(state.ui_screen == MENU_TOP);
                press(KEY_ESC);
                REQUIRE((image() == before));
                if (state.ui_screen == MAIN_VFO) {
                    /* Red: the VFO, and memory mode again */
                    press(KEY_ESC);
                    REQUIRE((image() == before));
                }
            }
        }
}

TEST_CASE("A mode without a channel stays on the frequency", "[ui][memch]")
{
    start(4);
    std::vector<uint8_t> before = image();
    /* With the keys: long 5, then M17's number */
    press(KEY_5, true);
    REQUIRE(state.ui_screen == MODE_PICK);
    press(KEY_2);
    REQUIRE(state.channel.mode == OPMODE_M17);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.rx_frequency == HZ);
    /* An edit of it is not one of the slot */
    state.channel.power = 5000;
    event(0, EVENT_STATUS);
    REQUIRE((image() == before));
    /* Nor after it is saved, as asked, in another one (zone 1, the first) */
    settings(CHEDIT_ACTION, 1);
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == CHEDIT_LIST);
    channel_t ch;
    REQUIRE(memch_read(0, &ch));
    REQUIRE(ch.mode == OPMODE_M17);
    before = image();
    state.channel.power = 2500;
    event(0, EVENT_STATUS);
    REQUIRE((image() == before));
    REQUIRE(memch_delete(0) == 0);
    toMode(OPMODE_NXDN);
    REQUIRE(state.channel.power == 1000);
    REQUIRE(state.channel.tx_frequency == HZ - 7600000);
}

TEST_CASE("An edit of a saved channel is written to it alone", "[ui][memch]")
{
    start(0);
    std::vector<uint8_t> before = image();
    settings(SETTINGS_FM, FM_WIDTH);
    press(KEY_RIGHT);
    if (state.channel.bandwidth == BW_25) {
        press(KEY_ENTER);
        press(KEY_RIGHT);
    }
    REQUIRE(state.channel.bandwidth == BW_12_5);
    event(0, EVENT_STATUS);
    REQUIRE((image() != before));
    for (size_t i = 0; i < SLOTS; i++) {
        channel_t ch;
        REQUIRE(memch_read((uint16_t)(FIRST + i), &ch));
        REQUIRE(ch.mode == slotMode[i]);
        REQUIRE(ch.bandwidth == BW_12_5);
        REQUIRE(ch.tx_frequency == HZ - 7600000);
    }

    /* The edit just before a mode change is kept too, on its own slot */
    state.channel.power = 5000;
    toMode(OPMODE_M17);
    chedits_flush();
    channel_t ch;
    REQUIRE(memch_read(FIRST, &ch));
    REQUIRE(ch.mode == OPMODE_FM);
    REQUIRE(ch.power == 5000);
}

TEST_CASE("The tools write no saved channel", "[ui][memch]")
{
    /* The range scan hops over the channel's own frequency, simplex */
    start(0);
    std::vector<uint8_t> before = image();
    state.settings.scanRangeLo = HZ;
    state.settings.scanRangeHi = HZ + 100000;
    settings(RANGE_SCAN_MENU, 3);
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == RANGE_SCAN);
    event(0, EVENT_STATUS);
    REQUIRE((image() == before));
    /* Asked for another mode, its own channel is in use after */
    toMode(OPMODE_DMR);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.tx_frequency == HZ - 7600000);
    REQUIRE((image() == before));

    /* And the band scope, its cursor there again */
    start(0);
    before = image();
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = KEY_MONI | KEY_0;
    event(msg.value);
    event(0);
    REQUIRE(state.ui_screen == SPECTRUM);
    press(KEY_UP);
    press(KEY_DOWN);
    REQUIRE((image() == before));
    toMode(OPMODE_FM);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.tx_frequency == HZ - 7600000);
    REQUIRE((image() == before));
}

TEST_CASE("YSF: red mutes a call, the receiver ends it", "[ui][ysf]")
{
    start(1);
    struct ysfCallInfo call;
    memset(&call, 0, sizeof(call));
    strcpy(call.src, "AB1CDE");
    ysf_statusCallStart(&call, 1000);
    REQUIRE(ysf_statusActive());
    (void)ysf_takeSkip();
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = KEY_ESC;
    event(msg.value);
    REQUIRE(state.ui_screen == MAIN_MEM);
    /* Ended here, the receiver would see no call to mute */
    REQUIRE(ysf_statusActive());
    REQUIRE(ysf_takeSkip());
    ysf_statusCallEnd(2000, true);
}
