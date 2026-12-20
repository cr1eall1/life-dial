/**
 * main.cpp — entry point. Brings up the display + input drivers, LVGL,
 * app state, and shows the initial screen.
 */

#include <Arduino.h>
#include <lvgl.h>
#include "display_driver.h"
#include "input_driver.h"
#include "app_state.h"
#include "led_driver.h"
#include "backlight.h"
#include "battery.h"
#include "haptic.h"
#include "game_save.h"
#include "net/table_sync.h"
#include "net/dial_link.h"
#include "screens/counter_screen.h"
#include "screens/setup_screen.h"
#include "board_config.h"

static lv_disp_drv_t disp_drv;
static uint32_t s_last_heartbeat_ms = 0;

void setup() {
    Serial.begin(115200);
#if ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT
    /* Native USB CDC: when the board is plugged into a PC but no serial
     * monitor has the port open, the TX buffer fills and every print then
     * blocks for the default timeout (~100 ms). That stalls loop() and
     * made the knob lag badly. Never block on logging. */
    Serial.setTxTimeoutMs(0);
#endif
    /* Native-USB boards (no separate USB-serial chip) need a beat for the
     * host OS to enumerate the CDC port and for you to get the monitor
     * open — without this, early prints are dropped on the floor before
     * anyone's listening, which looks identical to "nothing ran at all". */
    delay(2000);
    Serial.println();
    Serial.println("=================================");
    Serial.printf("MTG Life Counter booting on %s\n", BOARD_NAME);
    Serial.println("=================================");

    Serial.println("[boot] lv_init()...");
    lv_init();

    Serial.println("[boot] display_driver_init()...");
    display_driver_init(&disp_drv);
    lv_disp_drv_register(&disp_drv);
    Serial.println("[boot] display driver registered OK");

    Serial.println("[boot] input_driver_init()...");
    input_driver_init();

    /* Shares the touch I2C bus, so after display/input init. */
    haptic_init();

    Serial.println("[boot] led_driver_init()...");
    led_driver_init();

    Serial.println("[boot] backlight_init()...");
    backlight_init();
    battery_init();

#if BOARD_HAS_TABLE_SYNC
    Serial.println("[boot] table_sync_init()...");
    table_sync_init();
#else
    Serial.println("[boot] table sync disabled on this board (radio stays off)");
#endif

    /* Seed Arduino's random() from the hardware RNG (esp_random() draws
     * from the ESP32's true hardware entropy source) so "random first
     * player" isn't the same pick every boot. */
    randomSeed(esp_random());

    app_state_load_counter_prefs();
    Serial.println("[boot] app_state_reset_game()...");
#if defined(BOARD_WAVESHARE_S3)
    app_state_reset_game(1, DEFAULT_START_LIFE);
#else
    app_state_reset_game(2, DEFAULT_START_LIFE);
#endif

    /* One-time default LED turn-color assignment (Red/Blue/Green/Purple
     * for P1-P4) — g_game is zero-initialized, which would otherwise
     * leave every player on the same color (index 0). This is a
     * preference like track_poison, so app_state_reset_game() itself
     * deliberately leaves it alone on every later New Game; it only
     * needs seeding once, here, at boot. */
    for (uint8_t i = 0; i < MAX_PLAYERS; i++) {
        g_game.player_led_color_idx[i] = i;
    }

#if defined(BOARD_WAVESHARE_S3)
    /* Pick the game back up where it was before the dial turned off. */
    if (game_save_restore()) Serial.println("[boot] resumed the saved game");
    Serial.println("[boot] counter_screen_create()...");
    counter_screen_create();
#else
    Serial.println("[boot] setup_screen_create()...");
    setup_screen_create();
#endif

    Serial.println("[boot] setup() complete, entering loop()");
}

void loop() {
    lv_timer_handler();
    input_driver_poll();
#if BOARD_HAS_TABLE_SYNC
    table_sync_poll();
#endif
    backlight_poll();
    battery_poll();
#if defined(BOARD_WAVESHARE_S3)
    dial_link_poll();   /* no-op unless hosting or joined */
    game_save_poll();
#endif

    /* Once-a-second heartbeat so a monitor opened late still confirms the
     * firmware is alive and looping, not just silently crashed. */
    uint32_t now = millis();
    if (now - s_last_heartbeat_ms >= 1000) {
        s_last_heartbeat_ms = now;
        Serial.printf("[heartbeat] uptime=%lus cpu=%luMHz bat_pin=%umV bat=%umV %u%%\n",
                      now / 1000, (unsigned long)getCpuFrequencyMhz(),
                      battery_pin_millivolts(), battery_millivolts(), battery_percent());
    }

#if defined(BOARD_WAVESHARE_S3)
    /* Snappy while in use; when idle (CPU slowed), sleep a little longer
     * between passes. The dial is sampled by a timer either way. */
    delay(backlight_cpu_is_slow() ? 5 : 1);
#else
    delay(5);
#endif
}
