# MTG Life Counter (LVGL, multi-board)

![CI](https://github.com/silvernova0/mtg-life-counter/actions/workflows/ci.yml/badge.svg)

A Magic: The Gathering life counter for three round ESP32 displays:

- **Meshnology ESP32-S3** — this is an Elecrow CrowPanel 1.28" ESP32-S3
  Rotary Display: GC9A01 panel + CST816D capacitive touch + a physical
  rotary encoder with push-button, plus a WS2812 ambient RGB LED strip,
  all present on the same board. Both touch (tap `+`/`-`) and the knob
  (turn to adjust, click to select/confirm, long-press for dice) work.
- **DIYmalls ESP32-C3** (ESP32-2424S012C-I-Y(B)) — capacitive touch only, direct tap `+`/`-` buttons
- **Waveshare ESP32-S3 Knob Touch LCD 1.8"** — 360x360 ST77916 QSPI display,
  CST816S touch, and rotary encoder (rotation only; no knob push-switch).
  Boots directly to a one-player counter with large digits; turn the dial to
  change life. There are no on-screen +/- buttons on this target.

One shared LVGL codebase drives all three. Board differences (pins, which input
device exists) live entirely in `boards/board_config.h` and
`src/input_driver.*`; the screens in `src/screens/` don't know or care
which board they're running on.

## This fork: turns, triggers and saved games (Waveshare knob)

This fork (cr1eall1/life-dial) adds a turn tracker with per-turn life
triggers to the Waveshare knob, for Commander games where some card
changes life every upkeep or end step. The rules match the web counter on
erikwallen.com (`public/magic/life/engine.js` there): the C++ port is
`src/turns.*`, checked by `tools/turns_test/`.

On the life screen:

- **Hold the life disc for about a second** to pass the turn. The
  active player's end-step triggers fire, the turn moves to the next
  player still in, and that player's upkeep triggers fire. The dial
  clicks at 0.4 s so you know the hold registered, then double-clicks
  (plus a buzz if any trigger fired) when the turn passes.
- A toast at the top says whose turn it is. If a trigger changed an
  opponent's life, it shows that change too (e.g. `OPP 1 -2`), since the
  opponent tracks their own life. **Tap the toast to undo** the pass.
  Undo gives back only the life the triggers moved, so dial turns made
  since then stay.
- The title over the life total shows `TURN 4: YOU` / `TURN 4: OPP 1`
  once turns have started (`LIFE` before that).
- Before turns start, holding the disc opens the **Turns** screen. It's
  also in the menu (swipe down) under **Turns & Triggers**.

The Turns screen has START / PASS TURN, UNDO, TRIGGERS, the number of
PLAYERS at the table (2-4; this dial is YOU and the rest are OPP 1-3), who
goes FIRST, and for 3-4 players an IN/OUT switch per opponent, so turn
order skips anyone knocked out. Tap a row to select it, then turn the knob
(or tap it again) to change it. HOLD TO STOP stops tracking turns (undo
brings it back).

TRIGGERS lists this game's triggers: tap one to edit it, hold to switch it
on or off, **+ ADD** for a new one. The editor starts from a preset (turn
the knob on PRESET): lose 1 on my upkeep, gain 1, drain 1 at my end step,
opponents lose 1, Sulfuric Vortex (2 to whoever's upkeep it is), everyone
loses 1, gain 2 at my end step. Then adjust WHOSE CARD (you or an
opponent), WHEN (your/their upkeep or end step, or each player's), WHO it
hits (the card's owner, each opponent, whose turn it is, everyone), the
AMOUNT, OWNER GAINS IT BACK (for drains), and LASTS (always, or a number
of firings, after which it switches itself off). SAVE keeps it; swiping
cancels.

The game (life, counters, turn, triggers) is saved to flash a couple of
seconds after it stops changing, and restored when the dial turns back
on. New Game clears the turn and the triggers.

Haptics use the board's DRV2605 vibration driver, which shares the touch
I2C bus (see `src/haptic.*`).

### Linking dials (multi-dial branch, untested on hardware)

Up to four knob dials can share one table: one turn order, one set of
triggers, and each dial shows the others' life over its title
(`OPP 38`, or `O1 38  O2 40` at a bigger table). Swipe down for the menu,
then **LINK DIALS**:

1. On the first dial, **Host a table**. It becomes seat 1.
2. On each other dial, **Join a table**, wait a second, tap **Refresh**,
   then tap the table (`TABLE 3F2A - 1 DIAL`). Join going around the table
   from the host: seats are given in join order, and turn order follows
   seats. A joined dial jumps back to its life screen.
3. Play as usual. Any dial can pass the turn (hold the disc) or undo (tap
   the toast); every dial gets the toast and buzz, and each dial applies
   the triggers' life changes to its own player. Triggers can be added or
   edited on any dial. A knocked-out dial drops out of the turn order by
   itself; seats with no dial keep the IN/OUT switch on the Turns screen.
4. **Leave table** / **Stop hosting** in the same menu turns the radio
   back off (the link uses the Wi-Fi radio, so a linked dial's battery
   runs down faster).

Each dial still sees itself as YOU: OPP 1 is the next player after you in
turn order, on every dial. The host runs the turn engine; the others send
it their commands and repeat them until the host confirms (ESP-NOW can
drop packets). New Game on the host clears the table's turns and
triggers; each player resets their own life. The protocol is in
`src/net/dial_link.*`, checked by `tools/dial_link_test/`.

## Hardware you'll need

Per player (or per device you want at the table — table sync links any
mix of these together, see below):

- One of:
  - **Meshnology ESP32-S3 Rotary Display** — sold as the Elecrow CrowPanel
    1.28" ESP32-S3 Rotary Display. Round 240×240 GC9A01 panel,
    CST816D capacitive touch, a physical rotary encoder with a
    push-button, and an onboard WS2812 ambient RGB LED — all on one
    board, nothing extra to wire up.
  - **DIYmalls ESP32-C3 round touch display** (ESP32-2424S012C-I-Y(B)) —
    round 240×240 GC9A01 panel + CST816S capacitive touch, no encoder, no
    onboard LED strip.
  - **Waveshare ESP32-S3 Knob Touch LCD 1.8"** — round 360×360 ST77916
    QSPI panel, CST816S capacitive touch, and a rotary encoder.
- A USB-C cable to match (data-capable, not charge-only) to flash and
  power each board.
- Either a Chrome/Edge browser (for the **web flasher**, no install
  needed — see below) or [PlatformIO](https://platformio.org/) if you'd
  rather build from source (see Building, below).

Nothing else is required — no soldering, no external LEDs/buttons/wiring.
Table sync is pure firmware (ESP-NOW over the boards' built-in WiFi
radios), so no extra hardware is needed for that either. Any combination
of the supported boards can share one table.

## Web flashing (no install needed)

**[silvernova0.github.io/mtg-life-counter](https://silvernova0.github.io/mtg-life-counter/)**
— pick your board, hit Connect, choose the serial port, hit Install. It
flashes the latest tagged release straight from your browser over
[Web Serial](https://developer.chrome.com/docs/capabilities/serial) —
same idea as the Knobby web flasher. Needs Chrome or Edge on desktop; the
page explains what to do if the board doesn't show up as a port. If you'd
rather build from source or you're on a browser/OS the web flasher
doesn't support, see Building below instead. The web flasher currently
offers the Meshnology and DIYmalls builds; use PlatformIO for the Waveshare.

Every push of a `vX.Y.Z` tag rebuilds and re-uploads the two web-flasher boards'
firmware automatically (`.github/workflows/release-firmware.yml`) — the
web flasher always points at the latest release, so publishing a new
tagged release is all it takes to update it.

## Features (v2)

- New-game setup: pick 1–4 players and starting life, then start (Waveshare
  boots directly into its one-player counter)
- Adaptive life-counter layout (1 big counter / 2 halves / 3 or 4 around
  the dial) with `+`/`-` per player
- **Swipe left** on the counter screen to reach the **menu screen**
  (swipe right, or the Back button / encoder long-press, to return). It
  holds everything that isn't a life total:
  - d20 dice roller (also still reachable via encoder long-press on the
    counter screen)
  - New Game button
  - Random first-player picker
  - Screen brightness slider
  - Theme cycle button (4 accent-color presets)
  - Ambient LED section (Meshnology board only — hidden automatically on
    boards without the LED strip): on/off switch, brightness slider, a
    cycle button for the strip's base color (8 presets), a **Turn
    Colors** switch, and one color-cycle button per active player to
    assign their turn color. With Turn Colors on, the strip switches to
    the current player's color the moment the encoder selects them
    (touch-only boards don't have a concept of "selected player", so this
    only does anything on the rotary board)
  - Switches to turn on extra counters: **Poison**, **Energy**, **Storm**
    (shared per-turn count with its own +/-/reset), **Commander Damage**
  - **Multiplayer (Sync)** section: link several of these boards at the
    table so every player's life/poison/energy/commander-damage/storm
    shows the same on every screen. See "Table sync" below.
- **Long-press a player's life total** (touch) to open
  their detail view — poison, energy, and commander damage taken from
  each opponent, each with its own +/- stepper. Only the sections you've
  turned on in the menu show up. Commander damage comes directly off that
  player's life total (same as any other hit) and the counter screen
  underneath updates live as you adjust it.
- Small poison/energy badge in the corner of each player's box on the
  main counter screen once those counters have a nonzero value
- Meshnology rotary controls: turning the knob adjusts the selected player;
  click cycles selection and long-press opens the dice roller or returns
  from the menu. On the Waveshare, the dial directly adjusts the one
  player's life total; touch and long-press the life total for the detail
  view, or swipe left to open the menu. Its encoder has no push switch.

## Project layout

```
platformio.ini          hardware build envs plus the wokwi_s3 simulator target
boards/board_config.h    per-board pin map + capability flags (BOARD_HAS_TOUCH / BOARD_HAS_ENCODER)
include/lv_conf.h         LVGL config (240/360 square displays, 16-bit color)
src/display_driver.*     LovyanGFX panel setup + LVGL flush callback
src/input_driver.*       touch -> LVGL pointer indev; encoder -> semantic events
src/app_state.*          game state: player life totals, extra counters, selected player, current screen
src/led_driver.*         ambient WS2812 LED strip control + its on/off/brightness/color/turn-color
                         runtime state (no-op on boards without a strip)
src/led_colors.*         named RGB palette shared by the ambient-color and per-player color pickers
src/net/sync_protocol.h  wire format (packed structs) for table sync over ESP-NOW
src/net/table_sync.*     ESP-NOW host/joiner logic: beacons, join/leave, action relay, state broadcast
src/ui/theme.*           shared colors + the cyclable runtime accent-color theme
src/screens/setup_screen.*    player count / starting life picker
src/screens/counter_screen.*  the main life-total screen
src/screens/menu_screen.*     settings/utility screen (dice, new game, random first player,
                               brightness, theme, LED, extra-counter toggles, multiplayer sync)
                               — swipe left to reach it
src/screens/dice_overlay.*    d20 roller modal
src/screens/player_detail_overlay.*  per-player poison/energy/commander-damage view (long-press a player)
tools/pin_finder/         standalone GPIO-scanner sketch (kept for any future board with unknown pins)
docs/                     the web flasher (GitHub Pages) — index.html + a manifest per board
.github/workflows/        CI (build check on every push) + release firmware builds (on tag push)
```

## Wokwi simulation

The `wokwi_s3` PlatformIO environment runs the same LVGL screens and encoder
driver on Wokwi's ESP32-S3, ILI9341 display, and KY-040 encoder. Install the
[Wokwi for VS Code extension](https://marketplace.visualstudio.com/items?itemName=wokwi.wokwi-vscode),
complete its license setup if prompted, then build and start the simulator:

```
pio run -e wokwi_s3
```

In VS Code, run **Wokwi: Start Simulator** from the Command Palette. Turn the
encoder to adjust the focused setup value or selected player's life, click to
change focus/player, and hold to start the game or open/close the dice roller.
The simulator target automatically merges the bootloader, partition table,
and firmware into the image Wokwi needs.

Wokwi's display is rectangular and has no touch input, so it is useful for
checking layout and encoder flows, but it does not reproduce the round bezel
or touch gestures of the physical boards. Table sync also requires multiple
physical radios and is not covered by this single-device simulation.

## Building

Requires [PlatformIO](https://platformio.org/) (CLI or the VS Code extension).

```
git clone https://github.com/silvernova0/mtg-life-counter.git
cd mtg-life-counter

pio run -e diymalls_c3              # build for the touch board
pio run -e diymalls_c3 -t upload    # flash it

pio run -e meshnology_s3            # build for the rotary board
pio run -e meshnology_s3 -t upload  # flash it

pio run -e waveshare_s3             # build for the Waveshare 1.8" knob display
pio run -e waveshare_s3 -t upload   # flash it
```

Dependencies (LVGL, TFT_eSPI, LovyanGFX) are pulled automatically by
PlatformIO's `lib_deps` on first build.

Uses the `huge_app.csv` partition scheme (set in `platformio.ini`) instead
of each board's default — table sync's WiFi/ESP-NOW stack doesn't fit in
the default scheme's ~1.25MB app slot (that scheme reserves a second slot
for OTA updates, which this project doesn't use). Needs a 4MB+ flash chip,
which all three boards have.

## Critical gotcha: display power-enable pins

The Meshnology/CrowPanel S3 board needs GPIO1 and GPIO2 driven HIGH before
the display panel will respond to *anything* — they're power-enable rails
(likely a level-shifter/LDO enable) for the panel's logic supply. This
isn't documented in the wiki or pin list anywhere; it only showed up in
the factory source code's `setup()`. Without it, the backlight can still
glow (it's a separate line) while the GC9A01 controller itself has no
power, which looks exactly like "nothing shows up" even though SPI
writes are happening. `display_driver_init()` in `src/display_driver.cpp`
handles this automatically via `PIN_DISPLAY_PWR_EN1`/`PIN_DISPLAY_PWR_EN2`
in `boards/board_config.h`.

## Board pinout status

The DIYmalls C3 and Meshnology S3 pinouts are confirmed. The Waveshare
target follows the [Waveshare ESP32-S3 Knob Touch LCD 1.8" wiki](https://www.waveshare.com/wiki/ESP32-S3-Knob-Touch-LCD-1.8)
and matching board configuration. Its encoder inputs on GPIO8/GPIO7 are
sampled every 3 ms; the serial monitor reports their levels and decoded
transitions once per second to help diagnose hardware input issues.

One thing worth checking once you have it running: `ENC_STEPS_PER_DETENT`
in `src/input_driver.cpp` assumes a common 4-pulses-per-detent encoder. If
turning the knob one physical "click" moves the life total by more or
less than 1, adjust that constant.

## Adding commander-art backgrounds (the feature you asked about)

LVGL images have to be compiled in as C arrays — you can't just drop a
PNG in `data/` and have it load at runtime. To add a background:

1. Convert your art with the [LVGL online image converter](https://lvgl.io/tools/imageconverter)
   (color format: `True color`, output: `C array`), sized to fit the
   region you want it behind (e.g. ~96x72 per player, or 240x240 for a
   1-player full-screen background).
2. Save the generated `.c` file into `data/` and `#include` it where
   needed (e.g. in `counter_screen.cpp`).
3. In `build_player_widget()`, add an `lv_img_create(cont)` behind the
   life label using `LV_IMG_DECLARE(your_image)` + `lv_img_set_src()`,
   and move the life label/buttons in front of it (LVGL draws children in
   creation order, so create the image first).

This wasn't wired up in v1 since it needs your actual art assets to be
useful — the hook point above is exactly where to add it.

## Table sync

Menu screen → **Multiplayer (Sync)** lets several supported boards (any
mix of the three) share one game: one device **hosts**, the
others **join** it, and from then on every linked device shows the same
life totals, poison/energy, commander damage, storm count, and LED
turn-color assignments — the host is the single source of truth, and
joiners' button presses become requests the host applies and broadcasts
back out.

- On the device that will hold "the" scoreboard: **Host Table**.
- On every other device: **Join Table (Scan)**, wait for it to appear in
  the list (beacons go out roughly once a second), tap it. That device
  jumps straight to the life-total screen once the host accepts.
- **Leave Table** / **Stop Hosting** disconnects. A joiner that loses the
  host (out of range, host stopped) shows "Lost connection to host" after
  ~5 seconds rather than silently going stale.
- Only the host can start a **New Game** — that button is hidden on
  joiners. Everything else (adjusting life, poison/energy, commander
  damage, storm, the extra-counter toggles) works identically from any
  device.

Under the hood this rides on **ESP-NOW**, not classic Bluetooth — see the
comment at the top of `src/net/sync_protocol.h` for why. No pairing step,
no phone app; it's device-to-device over the built-in WiFi radios
already have.

**Testing with one device:** ESP-NOW needs two physical radios talking to
each other, so this can't be exercised solo in a simulator — you'll want
at least two flashed boards (any mix of the two board types) within WiFi
range of each other to see it work end to end.

**v1 limitations, worth knowing before you rely on this at a table:**
- Table and device names are fixed strings ("MTG Table" / "Player") —
  there's no on-device keyboard yet to type your own, so with more than
  one table hosting nearby the scan list won't tell them apart by name.
  (`host_btn_cb`/`join_btn_cb` in `menu_screen.cpp` are the one-line spots
  to wire in real names once there's a text-entry UI.)
- The discovered-table list and the "Hosting (N joined)" status only
  refresh when you tap **Refresh List** / reopen the menu — they don't
  live-update while you're looking at them.
- No passphrase/encryption on the ESP-NOW traffic — anyone else's
  ESP-NOW device in range that happens to guess a matching protocol magic
  could in principle interact with a hosted table. Fine for a living-room
  game night, not something to expose at an event with strangers'
  hardware around.
- If two devices' New Game player counts disagree, joining always wins —
  a joiner's own local player count is overwritten by whatever the host
  sends the moment it joins.

## Known v2 simplifications

- 3-player layout uses horizontal-band-ish positions rather than true
  120° pie wedges — readable, but a true wedge layout (via `lv_canvas` or
  masked arcs) would look nicer. Left as a v2 idea.
- Two-player layout doesn't rotate the top player's number 180° (so
  players sitting across from each other can each read their own number
  right-side-up), which most polished life-counter apps do. LVGL labels
  can't be rotated directly pre-v9; doing this needs rendering the label
  to a canvas and rotating that. Flagged here rather than skipped
  silently.
- No persistence — life totals (and the extra counters) reset on
  reboot/power-loss, though theme, the extra-counter on/off switches, and
  the LED settings (ambient color, Turn Colors, per-player color
  assignments) are meant as session-to-session preferences and are simply
  kept in RAM until power is lost (fine for a single sit-down; shout if
  you want values saved to flash between games/boots).
- Table sync state (hosting/joined/scanning) is also RAM-only — a reboot
  drops a device out of its table and it has to Host/Join again.
- Storm count is a single shared counter (matches the paper rule — reset
  it yourself each turn from the menu screen) rather than tracked per
  player.
- The menu screen's brightness slider calls `gfx.setBrightness()`
  directly — it isn't saved anywhere, so it resets to full brightness on
  reboot along with everything else above.

## Contributing

Issues and pull requests are welcome — board pin reports for other
round-display ESP32 boards, layout/UI polish, and progress on any of the
v1/v2 items listed above are all useful. There's no formal process here;
open an issue describing what you're seeing (board, PlatformIO env, and a
serial log if it's a boot/crash problem) or send a PR.

## Releasing a new version

```
git tag -a vX.Y.Z -m "vX.Y.Z"
git push origin vX.Y.Z
```

That's it — pushing the tag triggers `release-firmware.yml`, which builds
all three targets, merges each into one flashable image, and attaches them
to the GitHub Release for that tag. The web flasher uses the Meshnology
and DIYmalls images from the *latest* release; flash the Waveshare build
with PlatformIO.

One-time setup for a fresh fork/clone of this repo: GitHub Pages needs to
be pointed at `docs/` once (Settings → Pages → Source: Deploy from a
branch → branch `master`, folder `/docs`) before
`https://<you>.github.io/mtg-life-counter/` goes live.

## License

[GPL-3.0](LICENSE) — see the LICENSE file for the full text. Anyone can
use, study, and modify this code; anyone who distributes a modified
version (including on a device they sell) must also make that version's
source available under GPL-3.0.
