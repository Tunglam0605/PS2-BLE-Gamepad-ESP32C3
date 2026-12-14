# TLA PS2 → BLE HID Gamepad (ESP32-C3)

ESP-IDF native firmware for the wired PS2 controller from `C3_v11.ino` (source SHA256: `22bb939507235c522ee906862946bd466759e043a410a531db4c33d74017e0e8`).
It does **not** use RF24/nRF24 and does not modify the original Arduino file.

## Wiring (unchanged)
- PS2 DAT → GPIO4 (input)
- PS2 CMD → GPIO5 (output)
- PS2 ATT/CS → GPIO6 (output)
- PS2 CLK → GPIO7 (output)
- Common GND required; PS2 DAT must never exceed 3.3 V at ESP32-C3 input. Use a level shifter if the controller runs at 5 V.
- GPIO4/GPIO5 may conflict with external JTAG usage.

## BLE HID report
Report ID=1, **9-byte payload**: 16 button bits, 4-bit hat + 4-bit padding, X/Y/Z/Rz 8-bit joystick axes, 8-bit Brake (L2) and Accelerator (R2).
D-Pad maps to hat. PS2 inputs are active-LOW. HID button usages follow Android guidance:
1 Cross/A, 2 Circle/B, 4 Square/X, 5 Triangle/Y, 7 L1, 8 R1, 9 L2, 10 R2, 11 Select, 12 Start, 14 L3, 15 R3.
L2/R2 are sent as **HID Button 9/10** and **Brake/Accelerator axes**. Firmware first requests extended DualShock2 `0x79` frames via command `0x4F`, reads L2/R2 pressure at bytes 20/21, and falls back to the digital pressed bits (0/255) on `0x73` or when pressure is zero. Actual pressure is present only if the connected controller supports and reports it. The 20 ms PS2 poll, neutral-on-loss, GPIO4/5/6/7, and GPIO8 LED behavior are unchanged.
Android left stick X/Y, right stick Z/Rz; analog Y=0 is up, X=0 is left. Hat 8 = neutral.
**Home/PS/Analog button:** a standard PS2 0x42 report has no independent Home bit. This firmware does not fabricate a Home event. `PS2_RAW` log emits changes in 9-byte reports (including mode) to help diagnose this specific controller.
Read interval 20ms (50Hz); device advertises as `TLA PS2 Gamepad`.
PS2 data older than 100ms sends neutral HID state. Reconfiguration retry after loss. BLE pairing bond uses Just Works (no keyboard/display).

## Build
Use an Espressif ESP-IDF environment:
```powershell
idf.py set-target esp32c3
idf.py build
idf.py -p COMx flash monitor
```
Use the actual port detected on your PC. Do not assume COM4 if multiple boards are connected.

## Onboard LED status (ESP32-C3 SuperMini)
- Blue onboard LED: GPIO8, active-LOW (GPIO8 is a boot strapping pin).
- Waiting for Bluetooth / re-advertising after disconnect: blink 500 ms ON + 500 ms OFF (1 Hz).
- BLE HID link connected: solid ON.
- `main/status_led.c` implements the indicator without blocking the 20 ms PS2 poll loop; `main/status_led.h` is its API.
- **Board caveat:** some ESP32-C3 DevKitM-1 boards have a WS2812/NeoPixel-type RGB LED on GPIO8, rather than a plain active-low blue LED. That model requires a separate RMT/LED-strip driver; the GPIO mode here targets SuperMini.

## Test & limitations
1. Test button/axis values in serial log before pairing.
2. Pair `TLA PS2 Gamepad` in Android Bluetooth settings. Confirm HID input with a gamepad tester.
3. Test input inside the target game separately: some Android games (including Liên Quân Mobile) do not natively map generic Bluetooth gamepads. A phone-side key-mapper may be required, subject to game policies. BLE HID alone cannot emulate capacitive screen touches.
4. Analog pressure face-button values, rumble feedback and force-feedback are not implemented; 16-bit PS2 digital buttons, 4 joystick axes and 2 simulated trigger axes are handled.
5. **After upgrading from the 7-byte HID firmware to this 9-byte HID version:** On Android forget/unpair `TLA PS2 Gamepad`, then scan/pair it again. BLE clients may cache the previous report map.
6. To diagnose L2/R2, keep USB serial at 115200 baud. After `PS2=1 mode=79` appears, press each trigger. Verify `PS2_EDGE ... L2=... R2=...`, release returns both to 0. If values stay zero despite pressure mode, inspect the physical buttons or PS2 controller contact/wiring; firmware cannot synthesize a real button press.
7. ANALOG/Home mode button is intentionally unused; the controller stays locked in analog mode.

PS2 parsing is from the provided source's 9-byte PS2 mode-0x73/0x79 frame. BLE transport is based on Espressif's ESP-IDF `esp_hid_device` example (Unlicense/CC0-1.0). The bundled `esp_hid_gap.c/h` originate from that example with no-I/O pairing fixes.
