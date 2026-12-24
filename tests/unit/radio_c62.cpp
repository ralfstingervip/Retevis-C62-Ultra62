/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The C62's radio driver on a BK4819 that only keeps its registers: the
 * transmit deviation (REG_40) of each mode.
 */

#include <catch2/catch_test_macros.hpp>
#include <string.h>
#include "drivers/baseband/BK4819.h"

static uint16_t regs[128];
static uint8_t cmd;
static bool haveCmd;

static int transfer(const struct spiDevice *, const void *tx, void *rx,
                    const size_t size)
{
    uint8_t reg = cmd & 0x7f;
    if (!haveCmd) {
        cmd = *(const uint8_t *)tx;
        haveCmd = true;
    } else if (tx != NULL && size == 2) {
        const uint8_t *b = (const uint8_t *)tx;
        regs[reg] = (uint16_t)((b[0] << 8) | b[1]);
    } else if (rx != NULL && size == 2) {
        ((uint8_t *)rx)[0] = (uint8_t)(regs[reg] >> 8);
        ((uint8_t *)rx)[1] = (uint8_t)regs[reg];
    }
    return 0;
}

static int pinMode(const struct gpioDev *, const uint8_t, const uint16_t)
{
    return 0;
}

static void pin(const struct gpioDev *, const uint8_t)
{
    haveCmd = false;
}

static const struct gpioApi api = { pinMode, pin, pin, NULL };
static const struct gpioDev c62_bk4819_gpio = { &api, NULL };
static const struct spiDevice spi = { transfer, NULL, NULL };
static const struct BK4819 c62_bk4819 = { &spi, { &c62_bk4819_gpio, 0 } };

#include "../../platform/drivers/baseband/radio_C62.cpp"

static const hwInfo_t hw = [] {
    hwInfo_t h;
    memset(&h, 0, sizeof(h));
    h.uhf_band = 1;
    h.uhf_minFreq = 400;
    h.uhf_maxFreq = 480;
    return h;
}();

extern "C" {
void delayUs(unsigned int)
{
}
void delayMs(unsigned int)
{
}
const hwInfo_t *platform_getHwInfo()
{
    return &hw;
}
void rtx_setTxRefuse(uint8_t)
{
}
#ifdef CONFIG_APRS
bool aprs_txAllowed(uint32_t)
{
    return true;
}
#endif
}

#define DEVIATION (regs[BK4819_REG_40] & 0x1fff)

TEST_CASE("C62 transmit deviation: YSF's own, the others' as measured",
          "[c62][radio]")
{
    static const enum opmode modes[] = {
        OPMODE_M17,   OPMODE_DMR, OPMODE_NXDN, OPMODE_P25, OPMODE_YSF,
#ifdef CONFIG_APRS
        OPMODE_APRS,
#endif
        OPMODE_DSTAR,
    };
    rtxStatus_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.rxFrequency = cfg.txFrequency = 439125000;
    cfg.txPower = 1000;
    bk4819_init(&c62_bk4819);
    /* The bits next to the field are not to change */
    regs[BK4819_REG_40] |= 0x2000;
    const uint16_t fm = regs[BK4819_REG_40];
    radio_init(&cfg);

    /* Each after each, also straight from YSF still transmitting */
    for (enum opmode from : modes)
        for (enum opmode to : modes) {
            INFO("mode " << int(from) << " to " << int(to));
            radio_setOpmode(from);
            radio_enableTx();
            REQUIRE(radioStatus == TX);
            radio_setOpmode(to);
            radio_enableTx();
            REQUIRE(radioStatus == TX);
            REQUIRE(DEVIATION == ((to == OPMODE_YSF) ? 0x15f7 : 0x1582));
            REQUIRE((regs[BK4819_REG_40] & 0xe000) == (fm & 0xe000));
            radio_disableRtx();
            radio_enableRx();
            REQUIRE(DEVIATION != 0x15f7);
            radio_setOpmode(OPMODE_FM);
            REQUIRE(regs[BK4819_REG_40] == fm);
            radio_enableTx();
            REQUIRE(radioStatus == TX);
            REQUIRE(regs[BK4819_REG_40] == fm);
            radio_disableRtx();
        }
}
