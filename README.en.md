# ESP32-C3 BLE Keypad (C3-Keypad)

[中文](README.md) | **English**

Turn an ESP32-C3 dev board plus a few tactile buttons into a Bluetooth (BLE HID) keypad for macOS:
**Enter, Backspace (hold to repeat), Copy ⌘C, Paste ⌘V, Space, Ctrl+A, ESC**, plus a **one-key display input switch**
and a **WS2812 status LED** (per-key colors). Pair once; it reconnects automatically after power cycles.

> This repo is distilled from a real build. It includes the fix for the classic
> "connected but nothing types" failure — see [The critical fix](#the-critical-fix-connected-but-nothing-types).

## Keys & wiring

Each button goes between a GPIO and GND. The firmware uses internal pull-ups, **no resistors needed**:

| Key | GPIO | Function | Notes |
|-----|------|----------|-------|
| 1 | GPIO4 | Enter | Single press = one Enter |
| 2 | GPIO5 | Backspace | Single press deletes one char; **hold 350 ms to auto-repeat** (60 ms interval) |
| 3 | GPIO6 | Copy ⌘C | **Hold = Ctrl+A** (screenshot shortcut, 350 ms) |
| 4 | GPIO7 | Paste ⌘V | |
| 5 | GPIO3 | Space | |
| 6 | GPIO20 | **Ctrl+A** (screenshot) | Single press fires immediately. Note: on Mac, select-all is ⌘A; Ctrl+A is a custom shortcut here |
| 7 | GPIO1 | **ESC** | This pin was reserved for battery sensing; now used as a key |
| 8 | GPIO10 | Display switch (F13) | Sends an F13 keycode; Hammerspoon on the Mac relays it to switch the monitor input. See [The switch key](#the-switch-key-one-key-display-input-switching) |
| — | GPIO0 | WS2812 status LED | See [WS2812 status LED](#ws2812-status-led) |
| — | GPIO8 | Onboard LED | Active low: **solid = BLE connected**, blinks on each keypress |

25 ms debounce; keypresses are ignored while BLE is disconnected.

## The switch key: one-key display input switching

The GPIO10 key does not drive the monitor directly. It sends an **F13** keycode (a key that doesn't
exist on normal keyboards, so nothing else claims it), and two pieces of Mac software do the rest:

```
Button → BLE F13 → Hammerspoon → switch-display.sh → m1ddc switches the monitor input
```

- The toggle script [`mac/switch-display.sh`](mac/switch-display.sh) reads the current input
  (USB-C = 21 / HDMI = 17 on the author's monitor) and writes the opposite. Three layers of safety:
  1. reads/writes retry on failure;
  2. falls back to **serial-addressed DDC** (the serial is auto-detected at script start; can be
     pinned manually with multiple monitors) — after switching to HDMI, the USB-C DisplayPort link
     may drop, the monitor vanishes from macOS's display list, and the default path fails with
     `Could not find a suitable external display`;
  3. every press runs `caffeinate -s -t 90` first, covering the window where a closed-lid Mac
     would otherwise sleep instantly when it "loses" its display.
- **Failure fallback = ESC**: the script exits 1 on failure; Hammerspoon then injects ESC into the
  frontmost window. Works regardless of which computer the board is plugged into (no USB serial needed).
- **Sleep policy** (`mac/init.lua`): external display present → the Mac may sleep; display gone
  (switched to the other machine) → hold a `PreventSystemSleep` assertion. A closed-lid Mac sleeping
  on display loss is exactly why "can't switch back" happens. The more drastic option is
  `sudo pmset -a disablesleep 1` (on Apple Silicon this disables all sleep, including clamshell).
- Hammerspoon binding (`~/.hammerspoon/init.lua`), with an on-screen toast after each trigger:

  ```lua
  hs.hotkey.bind({}, "f13", function()
    local out = hs.execute(os.getenv("HOME") .. "/bin/switch-display.sh 2>&1")
    hs.alert.show((out:gsub("[\r\n]+$", "")), 1.5)
  end)
  ```

> Field note: a loose Dupont wire makes F13 fire in bursts — the screen keeps jumping to the other
> computer. It looks alarmingly like malware; check the button wiring first.

## WS2812 status LED

One WS2812 on GPIO0 (VCC → 5V/3V3, GND → GND, DIN → GPIO0). All effects are non-blocking.
Global brightness cap `RGB_MAX = 5` (0–255) — one constant scales every effect.

**Key colors: solid while held, 1.2 s fade on release** —

| Key | Color |
|-----|-------|
| Backspace | Red (stays lit during auto-repeat) |
| Enter | Green |
| Space | White |
| Copy ⌘C | Blue |
| Paste ⌘V | Yellow |
| Ctrl+A | Magenta |
| ESC | Amber |
| Display switch | Cyan (on press) → purple (on secondary display) / cyan (back on primary) |

**Idle breathing:**

| Effect | State |
|--------|-------|
| Slow blue breathing (3 s) | Connected, idle |
| Fast blue breathing (1.2 s) | BLE disconnected, waiting to reconnect |
| One green blink | Moment of reconnection |

**Quiet gate**: for 10 s after the last keypress, breathing and the connection blink never appear
(fade completes to off) so breathing blue can't fight with key colors during rapid typing.
Effects triggered by incidental BLE drop/reconnect are gated the same way.

Primary/secondary colors come back from the Mac: after a successful switch the script writes one
char to the board's USB serial (`M` = primary / `S` = secondary). When the board is powered
elsewhere and no serial is available, it degrades to "cyan on press".

> Low-battery red and charging amber effects need a battery and charge-sensing circuit, which this
> board (SuperMini-class) doesn't have — not implemented yet. The battery-sensing pin was reserved
> on GPIO1, now used for ESC; the pinout will be revisited when the battery mod lands.

## Auto sleep (power saving)

**After 30 minutes without any keypress, the board enters deep sleep**: WS2812 and onboard LED off,
BLE disconnected, USB serial gone — power draw drops to microamps (no more dead battery overnight).

**Wake up by pressing Enter / Space / Backspace** — the board reboots and BLE reconnects automatically
within seconds, lighting resumes.

> Hardware limit: on ESP32-C3 only GPIO0–5 can wake from deep sleep, so the wake keys are Enter(4),
> Space(3) and Backspace(5). **The switch key(10), Ctrl+A(20) and ESC(1) cannot wake the board** —
> press Enter first, then use it as usual. A keypress that lands while BLE is still reconnecting is
> ignored; just press again.

## Why BLE instead of USB?

The ESP32-C3's native USB is a **fixed-function** USB serial/JTAG controller with **no programmable
USB OTG**, so it cannot emulate a USB HID keyboard (`USBHIDKeyboard` is compiled out by
`SOC_USB_OTG_SUPPORTED`; only ESP32-S2/S3 have it). **BLE is the only path** for a C3 keypad.

## The critical fix: "connected but nothing types"

If you do BLE HID on ESP32-C3/S3, you'll very likely hit this:

- Mac Bluetooth settings show **Connected**, onboard LED solid
- Firmware logs show every keypress being sent
- **Nothing happens** on the Mac
- Serial log repeatedly shows `E (xxx) BT_BTM: BTM_GetSecurityFlags false`

Root cause: the Bluedroid stack on C3/S3 has an SMP pairing bug
([espressif/arduino-esp32#7364](https://github.com/espressif/arduino-esp32/issues/7364)).
Any pairing mode that requires **SC (Secure Connections)** fails the handshake, the link is never
encrypted, and macOS silently drops unencrypted HID reports per spec.

Fix: use **bond-only** authentication (Just Works, no SC/MITM).
The bundled `lib/ESP32-BLE-Keyboard/` already carries the patch (see [the patch notes](lib/ESP32-BLE-Keyboard/PATCHES.md)):

```c
pSecurity->setAuthenticationMode(ESP_LE_AUTH_BOND);
```

Verified on Android / iOS / Windows / macOS
([T-vK/ESP32-BLE-Keyboard#169](https://github.com/T-vK/ESP32-BLE-Keyboard/issues/169)).

## Build & flash

### arduino-cli (recommended; how this repo was verified)

```bash
~/bin/arduino-cli compile \
  --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc \
  --library ./lib/ESP32-BLE-Keyboard \
  --upload -p /dev/cu.usbmodemXXXX \
  ./firmware/hid-keypad
```

Key points:

- `CDCOnBoot=cdc` is **mandatory** — otherwise `Serial` goes to the GPIO20/21 hardware UART and the USB port stays silent
- The `upload` subcommand doesn't accept `--library`; use the combined `compile --upload`
- **Don't `erase_flash` on routine reflashes**: the bond keys live in NVS, so the board reconnects automatically after reflashing. Only erase everything when pairing is truly broken (then "Forget this device" on the Mac and re-pair)

### Arduino IDE

1. Copy the whole `lib/ESP32-BLE-Keyboard/` directory into `Documents/Arduino/libraries/`
2. Board: **ESP32C3 Dev Module**, set `USB CDC On Boot` to **Enabled**
3. Open `firmware/hid-keypad/hid-keypad.ino` and upload

## Troubleshooting

| Symptom | Fix |
|---------|-----|
| BLE connected but keys do nothing | Check serial for `BTM_GetSecurityFlags false` → SC pairing bug. Confirm the patch, then **re-pair from scratch** (full reset: `erase_flash` → reflash → Forget device on Mac → reconnect) |
| No serial output at all | Missing `CDCOnBoot=cdc` |
| LED doesn't blink, no keypress logs | Wiring. Short the GPIO to GND with a Dupont wire to simulate a press |
| Serial port gone after reset | C3 re-enumerates USB on reset, the device number may increment — run `ls /dev/cu.usbmodem*` again |
| Can't switch back from HDMI to USB-C | The DP link drops when the monitor switches away and macOS loses the display; m1ddc reports "Could not find a suitable external display". The script already falls back to serial-addressed DDC (auto-detected; pin `SER` in `mac/switch-display.sh` if you have multiple monitors) |
| No response for a few seconds after Mac wakes | Normal BLE reconnect latency; one keypress wakes the link |

## Layout

```
├── firmware/hid-keypad/hid-keypad.ino   # Firmware (wiring documented in comments)
├── lib/ESP32-BLE-Keyboard/              # T-vK BLE keyboard library + C3/core-3.x patches
│   ├── BleKeyboard.cpp / .h
│   └── PATCHES.md                       # Deltas vs upstream
├── mac/switch-display.sh                # Mac-side toggle script (m1ddc + serial fallback)
├── mac/init.lua                         # Hammerspoon config (hotkey / ESC fallback / sleep policy)
└── LICENSE
```

## Credits

- [T-vK/ESP32-BLE-Keyboard](https://github.com/T-vK/ESP32-BLE-Keyboard) (MIT) — the base for `lib/`
- [espressif/arduino-esp32#7364](https://github.com/espressif/arduino-esp32/issues/7364) — the C3/S3 pairing bug discussion
- [T-vK/ESP32-BLE-Keyboard#169](https://github.com/T-vK/ESP32-BLE-Keyboard/issues/169) — the `ESP_LE_AUTH_BOND` fix

## License

[MIT](LICENSE)
