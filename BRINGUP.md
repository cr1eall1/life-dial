# Waveshare knob bring-up checklist

For the first board (ESP32-S3 Knob Touch LCD 1.8"). The firmware builds
clean but has never run on this hardware, so check each part in order and
note what's off.

## 0. Tools (once)

### Mac

Open Terminal. If Homebrew isn't installed, install it from https://brew.sh
first (it also sets up git). Then:

    brew install platformio esptool
    git clone https://github.com/cr1eall1/life-dial.git
    cd life-dial

The board's ESP32-S3 uses its own USB port, so the Mac needs no driver.
Use a USB-C cable that carries data (some charge-only cables don't).

### Windows

From PowerShell:

    python -m pip install --user platformio esptool

Builds take ~5 minutes the first time (toolchain download), ~2 after.

## 1. Find the port and back up the stock firmware

The USB-C port reaches one chip at a time; flipping the plug switches
between the ESP32-S3 (the life counter) and the ESP32-U4 (audio chip).

- **Mac:** plug in, then `ls /dev/cu.usbmodem*`. The S3 shows up as
  something like `/dev/cu.usbmodem1101`. Use that wherever PORT appears.
- **Windows:** Device Manager -> Ports -> COMx. Use that as PORT.

Back up Waveshare's demo before flashing anything (takes a minute or two):

    esptool --port PORT --chip esp32s3 read_flash 0 0x1000000 s3-stock.bin

On Windows, or with an older esptool, the command is
`python -m esptool` or `esptool.py` instead of `esptool`.
If it says "wrong chip", flip the plug. Keep the .bin; writing it back
with `write_flash 0 s3-stock.bin` restores Waveshare's demo.

## 2. Flash

From the `life-dial` folder:

    pio run -e waveshare_s3 -t upload --upload-port PORT
    pio device monitor --port PORT

(Windows: `python -m platformio` in place of `pio`.)

If the upload can't connect, hold the BOOT button, plug the cable in (or
tap RESET while holding BOOT), let go, and run the upload again. After a
BOOT-mode upload, unplug and replug (or tap RESET) to start the firmware.
On a Mac the port name can change after a reset, so rerun the `ls`.

The monitor should show the boot banner, then
`[haptic] DRV2605 found, device id 3` (or 7), then a heartbeat every
second with the battery reading. Ctrl+C leaves the monitor.

### Pins

`boards/board_config.h` pins were checked on Dec 20 against two
independent projects for this board (VolosR's Knob18Meters, based on
Waveshare's demo code, and muness/roon-knob): display QSPI 13 (clock),
15-18 (data), 14 (CS), 21 (reset), 47 (backlight); touch I2C 11/12 at
0x15, reset 10; encoder A 8, B 7; DRV2605 at 0x5A on the touch bus;
battery on GPIO1 with a 2x divider. Waveshare's own schematic wasn't
reachable for a direct check, so the board itself is the final word.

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

## 4. Two dials (multi-dial-sync branch)

Needs a second board. On each board, from the `life-dial` folder:

    git fetch
    git checkout multi-dial-sync
    pio run -e waveshare_s3 -t upload --upload-port PORT

The build alone (`pio run -e waveshare_s3`, no board plugged in) is
worth running first: this branch has only been compile-checked against
LVGL with stand-in ESP32 headers, never built with the real toolchain.

Then, with both on:

- [ ] Dial A: menu -> LINK DIALS -> **Host a table**. Monitor shows
      `[link] radio on` and `[link] hosting table ...`.
- [ ] Dial B: **Join a table**, **Refresh**, tap the table. B returns to
      its life screen; A's monitor shows `[link] dial joined as seat 2`.
- [ ] Turn B's knob: A shows `OPP` and B's life over its title within a
      second, and the other way round.
- [ ] Hold A's disc to start turns: both dials show the turn and buzz.
- [ ] On B add PRESET "LOSE 1 MY UPKEEP" and save: it shows on A's
      trigger list as OPP 1's. Pass to B: B loses 1, A's toast says
      `OPP 1 -1`. Tap the toast on either dial: the life comes back.
- [ ] Walk B out of range for 5 s: its menu says "Can't hear the host";
      back in range it catches up without double-applying anything.
- [ ] **Leave table** on B, **Stop hosting** on A: `[link] radio off`.

If the knob board's CPU scaling and the radio don't get along (resets or
the link dropping while idle), say so: the fix is keeping the CPU at full
speed while linked.

## 5. Later
- Optional: `tools/u4_sleep` puts the audio chip to sleep for battery
  life (back up its flash first; steps in its platformio.ini).
