# BLECandle three-board bench prototype

Hardware
--------
Target: nRF51822 revision 3, 256 KiB flash and at least 16 KiB RAM.
Confirm the exact chip marking and module wiring before programming. The
default candle build drives GPIO P0.01 active-high, based on the GPIO in
the original firmware. Confirm polarity and use the board's LED driver or an
appropriate current-limited LED. Use an SWD debugger to identify and back up
each board's existing flash and UICR before replacing the SoftDevice.

The three application HEX files are built against Nordic nRF5 SDK 12.3.0
and S130 2.0.1. They begin at 0x0001B000 and require S130, not S110.
Use Nordic's original s130_nrf51_2.0.1_softdevice.hex from
components/softdevice/s130/hex in the SDK:
https://files.nordicsemi.com/ui/native/nRF5-SDK/external/nRF5_SDK_v12.x.x/

To create a combined image locally after confirming the hardware:
  node merge-blecandle-hex.cjs PATH_TO_S130_HEX coordinator.hex coordinator-with-s130.hex
Repeat with candle-a.hex and candle-b.hex. The merge script checks the
address ranges, checksums, and application vector layout. The downloaded
Nordic SoftDevice is supplied separately by Nordic.

Phone bench test
----------------
Use Nordic nRF Connect for Mobile on iOS or Android. Scan for BLECandle Hub,
BLECandle A, and BLECandle B. Connect to each in turn and write the same
fresh, random 16-byte value as HEX bytes to the Enroll characteristic.
Generate the value locally, for example:
  node -p "require('node:crypto').randomBytes(16).toString('hex')"
Use a Write Request. The characteristic requires link encryption. Accept
the phone's Bluetooth pairing prompt if shown. The device accepts one
enrollment per power cycle. Disconnect after enrolling each candle.

Service   ff0f2010-0a1a-47b2-ec4e-8a43e4a1207d
Enroll    ff0f2011-0a1a-47b2-ec4e-8a43e4a1207d
Control   ff0f2012-0a1a-47b2-ec4e-8a43e4a1207d (hub only)

Keep the phone connected to BLECandle Hub and write four HEX bytes to
Control. Leave a second between writes for this bench build.

  03 24 00 00   Turn both on, retaining brightness and speed
  01 04 00 00   Turn A off only
  02 08 23 00   Set B brightness to 35%, retaining power and speed
  02 10 00 5F   Set B flicker speed to 95%, retaining power and brightness
  03 40 00 05   Set both to 0.5 pronounced dips per ten seconds
  03 04 00 00   Turn both off
  04 3C 64 32   Turn the hub LED on at full brightness and normal speed
  04 40 00 0A   Set the hub to one pronounced dip per ten seconds
  04 40 00 00   Disable pronounced dips on the hub

Byte 0 selects A (01), B (02), both (03), or the local hub LED (04). Byte 1 is a bitmask:
04 sets power, 08 sets brightness, 10 sets speed, and 20 means power on
when 04 is present. Bytes 2 and 3 are brightness and speed (0-100).
Flag 40 uses byte 3 for flicker rate in tenths of a dip per ten seconds
(decimal 0-100). A value of zero disables pronounced dips. The default is
0.3 dips per ten seconds, about one every 33 seconds, with random spacing.
Speed controls how fast the LED dims and recovers. Set speed and flicker
rate in separate writes because both settings use byte 3.
Unselected fields keep their existing values. Group rate commands require
the updated firmware on the receiving candles.

Bench behavior
--------------
The hub broadcasts each command in a 550 ms burst while connected.
Receivers verify a truncated AES-CMAC and skip duplicate revisions. The
phone's successful write confirms delivery to the hub. Confirm candle
response visually. No per-candle acknowledgement is implemented.

This build uses temporary Just Works pairing and enrollment in RAM.
After any board reboots, power-cycle and re-enroll the set together with a
fresh key. The embedded flicker and phone pairing have been exercised on the
round hub. Group delivery to two physical receivers and battery current
remain to be measured.

Build
-----
Use Arm GNU Toolchain 10.3 and Nordic nRF5 SDK 12.3.0. Set CANDLE_NRF5_SDK
to the SDK directory and CANDLE_ARM_GCC_BIN to the compiler's bin directory.
From the bench directory, run `node build-blecandle-bench.cjs`. The script
writes to the local `build` directory. Set `CANDLE_BENCH_BUILD_DIR` to
select another location.
Set CANDLE_LED_PIN and CANDLE_LED_ACTIVE_LOW before building if the actual
board uses a different LED GPIO or polarity.

## Board tools

Use the Olimex ARM-USB-TINY-H with the SWD adapter and OpenOCD's
`interface/ftdi/olimex-arm-usb-tiny-h.cfg`,
`interface/ftdi/olimex-arm-jtag-swd.cfg`, and `target/nordic/nrf51.cfg`.
The round board was programmed at a 100 kHz adapter speed.

- `backup-nrf51.tcl` takes an existing `backup_dir` and an optional
  `expected_ficr` containing the three hex words read from 0x1000005c.
  It reads 256 KiB of flash and UICR twice. Compare the two sets before
  using the backup.
- `flash-coordinator.tcl` takes `firmware`, `expected_ficr`, and an optional
  `expected_app` containing the two hex vector words read from 0x1b000.
  Pass the application-only coordinator HEX to a board that already has
  S130 2.0.1. The script checks chip identity and bootloader configuration,
  verifies the written image, and restarts the board.
- `scan-blecandle-hub.ps1` checks for the hub advertisement from Windows.
