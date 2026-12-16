#include "haptic.h"
#include "board_config.h"

#if BOARD_HAS_HAPTIC

#include <Arduino.h>
#include <LovyanGFX.hpp>

/* DRV2605 registers (TI datasheet, SLOS825). */
#define DRV_REG_STATUS    0x00
#define DRV_REG_MODE      0x01
#define DRV_REG_RTP       0x02
#define DRV_REG_LIBRARY   0x03
#define DRV_REG_WAVESEQ1  0x04
#define DRV_REG_WAVESEQ2  0x05
#define DRV_REG_WAVESEQ3  0x06
#define DRV_REG_GO        0x0C
#define DRV_REG_OVERDRIVE 0x0D
#define DRV_REG_SUSTAINP  0x0E
#define DRV_REG_SUSTAINN  0x0F
#define DRV_REG_BRAKE     0x10
#define DRV_REG_AUDIOMAX  0x13
#define DRV_REG_FEEDBACK  0x1A
#define DRV_REG_CONTROL3  0x1D

#define DRV_MODE_INTTRIG  0x00
#define DRV_FEEDBACK_LRA  0x80   /* N_ERM_LRA: 1 = LRA, 0 = ERM */
#define DRV_CONTROL3_ERM_OPEN_LOOP 0x20
#define DRV_LIBRARY_ERM_A 0x01

static bool s_ok = false;

static bool wr(uint8_t reg, uint8_t val) {
    return lgfx::i2c::writeRegister8(HAPTIC_I2C_PORT, HAPTIC_I2C_ADDR, reg, val).has_value();
}

void haptic_init() {
    /* The chip answers with its device ID in STATUS bits 7..5
     * (3 = DRV2605, 7 = DRV2605L). Anything else: leave haptics off. */
    auto status = lgfx::i2c::readRegister8(HAPTIC_I2C_PORT, HAPTIC_I2C_ADDR, DRV_REG_STATUS);
    if (!status.has_value()) {
        Serial.println("[haptic] DRV2605 not answering; vibration off");
        return;
    }
    uint8_t id = status.value() >> 5;
    Serial.printf("[haptic] DRV2605 found, device id %u\n", id);

    /* Same bring-up as Adafruit's and Waveshare's demos: ERM motor, open
     * loop, built-in library A, internal trigger (write GO to play). */
    bool ok = wr(DRV_REG_MODE, DRV_MODE_INTTRIG) &&
              wr(DRV_REG_RTP, 0x00) &&
              wr(DRV_REG_WAVESEQ1, HAPTIC_CLICK) &&
              wr(DRV_REG_WAVESEQ2, 0x00) &&
              wr(DRV_REG_OVERDRIVE, 0x00) &&
              wr(DRV_REG_SUSTAINP, 0x00) &&
              wr(DRV_REG_SUSTAINN, 0x00) &&
              wr(DRV_REG_BRAKE, 0x00) &&
              wr(DRV_REG_AUDIOMAX, 0x64) &&
              lgfx::i2c::bitOff(HAPTIC_I2C_PORT, HAPTIC_I2C_ADDR, DRV_REG_FEEDBACK, DRV_FEEDBACK_LRA).has_value() &&
              lgfx::i2c::bitOn(HAPTIC_I2C_PORT, HAPTIC_I2C_ADDR, DRV_REG_CONTROL3, DRV_CONTROL3_ERM_OPEN_LOOP).has_value() &&
              wr(DRV_REG_LIBRARY, DRV_LIBRARY_ERM_A);
    s_ok = ok;
    if (!ok) Serial.println("[haptic] DRV2605 setup failed; vibration off");
}

bool haptic_available() { return s_ok; }

static void play_seq(uint8_t a, uint8_t b) {
    if (!s_ok) return;
    wr(DRV_REG_WAVESEQ1, a);
    wr(DRV_REG_WAVESEQ2, b);
    wr(DRV_REG_WAVESEQ3, 0x00);
    wr(DRV_REG_GO, 0x01);
}

void haptic_play(haptic_effect_t effect) { play_seq(effect, 0x00); }
void haptic_play2(haptic_effect_t first, haptic_effect_t second) { play_seq(first, second); }

#else

void haptic_init() {}
bool haptic_available() { return false; }
void haptic_play(haptic_effect_t) {}
void haptic_play2(haptic_effect_t, haptic_effect_t) {}

#endif
