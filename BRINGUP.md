# Waveshare knob bring-up checklist

For the first board (ESP32-S3 Knob Touch LCD 1.8"). The firmware builds
clean but has never run on this hardware, so check each part in order and
note what's off.

## 0. Tools (once)

PlatformIO and esptool, from PowerShell:

    python -m pip install --user platformio esptool

Builds take ~5 minutes the first time (toolchain download), ~2 after.

## 1. Back up the stock firmware

The USB-C port reaches one chip at a time; flipping the plug switches
between the ESP32-S3 (the life counter) and the ESP32-U4 (audio chip).
Plug in, find the port in Device Manager (Ports -> COMx), then:

    python -m esptool --port COMx --chip esp32s3 read_flash 0 0x1000000 s3-stock.bin

If it says "wrong chip", flip the plug. Keep the .bin; writing it back
with `write_flash 0 s3-stock.bin` restores Waveshare's demo.

## 2. Flash

    cd life-dial
    python -m platformio run -e waveshare_s3 -t upload
    python -m platformio device monitor

The monitor should show the boot banner, then
`[haptic] DRV2605 found, device id 3` (or 7), then a heartbeat every
second with the battery reading.

## 3. Check, in order

- [ ] **Screen** lights up with the life ring and 40. Blank: check the
      serial log for where boot stops, and the display pins in
      `boards/board_config.h` against Waveshare's schematic.
- [ ] **Touch**: tap the disc opens COUNTERS; swipes left/right/up/down
      open history / theme / brightness / menu.
- [ ] **Knob**: one detent = one life. If it jumps 2 or 4, change
      `ENC_STEPS_PER_DETENT` in `src/input_driver.cpp`. If it runs
      backwards, swap `PIN_ENCODER_A` / `PIN_ENCODER_B` in
      `boards/board_config.h` (A = GPIO8, B = GPIO7 per the schematic).
- [ ] **Vibration**: hold the disc; a click at ~0.4 s. If the log says
      "not answering", the driver isn't at 0x5A on the touch bus (pins 11
      and 12). If it answers but nothing buzzes, the motor may be an LRA,
      not an ERM: set the N_ERM_LRA bit and library 6 in `src/haptic.cpp`.
- [ ] **Turns**: hold the disc 1 s -> Turns screen. Set PLAYERS 2,
      FIRST YOU, START. Back on the life screen the title reads
      `TURN 1: YOU`. Hold 1 s -> toast `OPP 1'S TURN`, double buzz. Tap
      the toast -> undone.
- [ ] **Triggers**: Turns -> TRIGGERS -> + ADD -> PRESET "LOSE 1 MY
      UPKEEP" -> SAVE. Pass to OPP 1 and back: life drops 1 on your
      upkeep, with a buzz. Add VORTEX 2 EACH with WHOSE CARD = OPP 1:
      on OPP 1's upkeep the toast shows `OPP 1 -2`.
- [ ] **Saved game**: change life, wait 5 s, power off with the side
      button, power on. Same life, turn and triggers. (The monitor logs
      `[save] game saved` and `[save] restored game`.)
- [ ] **Battery**: unplug; the menu's battery bar reads something sane.

## 4. Later

- Second board, then two-dial sync of turns and triggers (table sync is
  off on this board today).
- Optional: `tools/u4_sleep` puts the audio chip to sleep for battery
  life (back up its flash first; steps in its platformio.ini).
