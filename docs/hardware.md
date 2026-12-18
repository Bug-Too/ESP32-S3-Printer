# Parts and wiring

**None of this has been tried on real hardware yet.** It follows the chips'
documentation. Please read the last section and tell me which board you have
before you solder anything.

## Parts

- An ESP32-S3 development board with at least 4 MB of flash. An ESP32-S2
  board works too; see [bring-up.md](bring-up.md) for the one extra command.
- The printer's own USB cable (square plug for the printer, flat USB-A plug
  on the other end).
- A way to plug that flat USB-A plug into the board. Which one depends on the
  board, see below. For most boards it is a "USB-A female breakout": a small
  USB socket on a board with four pins.
- Four short jumper wires.
- A USB phone charger (5 V, 1 A or more) and a cable for the board.

## The 5 V rule

The printer has its own mains power, but it only notices that something is
connected when it sees 5 V on its USB cable. The ESP32's USB pins carry data
only. So the wiring has to put 5 V on the socket the printer plugs into. If
the status page says "No printer found" with everything plugged in, missing
5 V is the first thing to check.

## Wiring

The ESP32's USB signals are on GPIO19 and GPIO20. This is fixed inside the
chip, for both the ESP32-S3 and the ESP32-S2.

### (a) Board with two USB sockets, such as the ESP32-S3-DevKitC-1

These boards have one socket marked "UART" (or "COM") and one marked "USB".
The "USB" socket usually cannot supply 5 V to a printer, so use a USB-A
breakout on the pin headers instead and leave the board's "USB" socket empty.

| USB-A socket pin | Usual wire colour | Board pin |
|---|---|---|
| 1, VBUS (5 V) | red | `5V` (sometimes marked `5V0` or `VIN`) |
| 2, D- | white | `GPIO19` |
| 3, D+ | green | `GPIO20` |
| 4, GND | black | `GND` |

- Keep the two data wires short, 10 cm or less, and about the same length.
- 5 V goes only to the socket's pin 1. Never to a GPIO pin.
- Power the board through its "UART" socket: from your computer while
  testing, from the phone charger afterwards.
- Then plug the printer's USB cable into the breakout socket.

### (b) Board with a full-size USB socket meant for devices

Some boards have a USB-A socket that already supplies 5 V, wired to GPIO19
and GPIO20. Plug the printer's cable straight in. No breakout is needed.

On some of these boards the 5 V is switched on by a GPIO pin (Espressif's
ESP32-S3-USB-OTG board is one). The firmware does not drive such a pin yet.
If you have one of these, tell me the board and I will add it.

## Which socket to flash from

Flash and read the serial log through the socket marked "UART" or "COM". The
log runs at 115200 baud. The firmware keeps the chip's own USB pins for the
printer, so nothing is logged there.

## Please confirm your board

The wiring above covers the common cases, but boards differ, and your first
message mentioned an ESP32-S2 while the diagram says ESP32-S3. Before wiring,
please tell me:

- the exact name printed on the board, or a link to where you bought it;
- how many USB sockets it has, and what is printed next to each.

Boards with a single USB socket (many "mini" and "zero" boards) can work, but
they need different steps for flashing and for reading the log, so ask first.
