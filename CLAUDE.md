# Custom fish tank firmware + Bluetooth phone app

## Goal
Replace the stock software on a Nikolatoy "Cyber Punk Electronic Pet Fish Tank" (holographic
aquarium, stock WiFi name `Nikolatoy_HA_UBA7`) with our own firmware, controlled from an
Android phone over Bluetooth LE.

## Status (2026-12-23)
- [x] Chip identified and unlocked, full backup made
- [x] Screen test flashed; picture, colors and position confirmed by photo, looking straight at the screen
- [x] View through the glass cube found on the device: view 2 (MADCTL 0x40)
- [ ] Fish firmware with BLE  <- next step
- [ ] Phone app

## Hardware: confirmed
- ESP32-PICO-D4 rev 1.1, dual core 240 MHz, 40 MHz crystal, 4 MB embedded flash, WiFi + BT, no PSRAM
- USB serial: CH340 (1a86:7523), appears as `/dev/ttyUSB0`
- Flash encryption off, secure boot off, JTAG and download mode not disabled
- 240x240 IPS screen, works with the ST7789 driver

| Signal | GPIO | Notes |
|---|---|---|
| MOSI | 23 | |
| SCLK | 18 | tested at 20 MHz |
| DC | 2 | |
| RST | 4 | |
| Backlight | 5 | active LOW |
| CS | none | not connected to the ESP32 |

Final screen settings, reported by the user from the device while looking through the cube:
`view=2 invert=1 bgr=0 backlight=LOW spi=3`

- MADCTL (0x36) = **0x40** (MX, mirror X). The cube mirrors the picture, so this looks mirrored when
  viewing the screen directly. That is correct.
- X/Y offset: 0 / 0
- Inversion ON (0x21), RGB order, RGB565 (0x3A = 0x55), SPI mode 3
- Backlight on GPIO 5, active LOW (invert the PWM duty for brightness)

Do not rely on a library's `setRotation()` presets: they may not include this mirror. Set MADCTL
directly after init and check that the offsets stay 0.

## Hardware: likely, NOT confirmed
- The board looks like a HoloCubic clone. The pins come from https://github.com/ClimbSnail/HoloCubic_AIO
  (`AIO_Firmware_PIO/src/common.h`)

## Motion sensor: confirmed (2026-12-24)
- MPU6050 at I2C 0x68 (WHO_AM_I 0x68), SDA 32 / SCL 33. Lies flat: gravity on +Z (~1.10 g) at rest.
- Stock firmware fed the fish on a double knock on the top (strings in the backup), and also
  reacted to side knocks, hard knocks and tilt (> 30 deg).
- A knock rings for ~200 ms (impact, then rebound with opposite sign): needs a 250 ms refractory.
- Top knocks show on Z, front/back on Y. Left/right weaker on X; not yet mapped reliably.
- Serial port can renumber (ttyUSB0 -> ttyUSB1); use /dev/serial/by-id/usb-1a86_USB_Serial-if00-port0

Do not use GPIO 6-11, 16 or 17: they belong to the embedded flash.

## Safety rules
- Backup of the original firmware: `~/fishtank-backup.bin` (4194304 bytes). Never overwrite, delete,
  commit or upload it. It may contain WiFi credentials.
- NEVER run an `espefuse` command containing `burn`. Those changes are permanent.
- Ask the user before every flash write or erase.
- Never power the main board from the battery board and the computer at once. While connected to the
  computer, the tank is switched off and the internal USB-C power plug is unplugged and insulated.
- Do not turn the small metal trimmer on the battery board: it probably sets the output voltage.
- The lithium battery stays live when the tank is unplugged. Do not short, press or pierce it.
- The outer USB-C port is on the battery board and showed no data connection. Program through the
  purple main board's own USB-C port.

## Commands
```
# esptool lives in a venv
~/fishtank/bin/esptool --port /dev/ttyUSB0 flash-id

# flash a merged image
~/fishtank/bin/esptool --port /dev/ttyUSB0 write-flash 0 <merged.bin>

# serial monitor (quit with Ctrl+])
~/fishtank/bin/python -m serial.tools.miniterm /dev/ttyUSB0 115200

# restore the original software
~/fishtank/bin/esptool --port /dev/ttyUSB0 write-flash 0 ~/fishtank-backup.bin
```

## Build notes
- The screen test was built with Arduino-ESP32 2.0.17 (ESP-IDF 4.4.7), board `pico32`, DIO flash
  mode, 40 MHz, 4 MB.
- PlatformIO suggestion: `platform = espressif32@6.9.0`, `board = pico32`, `framework = arduino`.
  Not yet built this way.
- If merging images by hand, generate the partition table from the CSV with `gen_esp32part.py`.
  The prebuilt `default.bin` has no MD5 and caused a boot loop in the emulator.
- Offsets: bootloader 0x1000, partitions 0x8000, boot_app0 0xe000, app 0x10000.
- Espressif's QEMU can boot-test images before flashing. It does not check the screen.

## Next step: fish firmware
The screen is solved, so start with the software. `screen_test.ino` is a working reference for the
init sequence. It starts in view 0, so use view 2 (MADCTL 0x40) in the new firmware.
Suggested order: static fish on black, then animation, then BLE, then saved settings.

## Proposed first version (user has not confirmed the details)
Firmware:
- Three text-style fish `><(((o>`: Fred (cyan, large), Koi (orange, medium), Violet (pink, small)
- Black background (dark areas look transparent in the cube), swaying seaweed, rising bubbles, food pellets
- Settings saved in flash (NVS / Preferences)
- BLE through NimBLE-Arduino, to save flash and memory
- Memory is tight: a full 16-bit frame is 115200 bytes. Consider an 8-bit buffer or drawing in strips.
- Static RAM (DRAM segment) is nearly full (since v0.6): new buffers of a few KB no longer link
  ("DRAM segment data does not fit"). Allocate them on the heap when needed (about 120 KB free).

Phone app:
- User's idea: a custom app that connects over Bluetooth
- Suggested: a Web Bluetooth page in Chrome on Android. It needs HTTPS (e.g. GitHub Pages) and a tap to connect.
- Controls: feed, rename, color, size, add/remove fish, background, brightness

BLE control is open to anyone nearby unless pairing or a PIN is added. Ask the user which they want.

## Working with the user
- On Linux, comfortable pasting terminal commands. Give exact commands and say what to expect.
- Work in small steps, each tested on the device before the next.
