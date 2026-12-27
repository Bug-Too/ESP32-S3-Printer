# ESP32-S3 printer bridge

A small ESP32 box that sits next to a Brother DCP-T220 and connects it to the
home network over Wi-Fi, so the printer can live outside the room with no
cable back, and still print and scan.

![How the parts connect](docs/images/printer-bridge-design.png)

The Orange Pi 5 stays where it is and keeps doing the clever work: it turns
print jobs into something the printer understands and shares the printer and
scanner with the iPhone and the PC. The ESP32 only carries traffic between
Wi-Fi and the printer's USB port.

## Where things stand

**Step 2 of 4. The bridge talks to the real printer (27 December 2026): it
finds the DCP-T220 on USB, and one A4 colour page was printed and scanned
through it over Wi-Fi, from a Mac. The Orange Pi prints and scans through it
too. The iPhone and the PC have not been tried yet.**

The board first needed its `USB-OTG` pads joined, so that its USB socket gives
the printer 5 V (see [docs/hardware.md](docs/hardware.md)).

| Step | What it adds | State |
|---|---|---|
| 0. Cable check (optional) | Proves the Orange Pi half with the printer still on its cable | Instructions written, in [host/README.md](host/README.md) |
| 1. Detect | The bridge joins Wi-Fi, notices the printer, and shows what it supports on a status page | Works on an ESP32-S3 with the owner's printer |
| 2. Print | Print through the bridge from the PC and the iPhone | One A4 colour page printed correctly from a Mac. One page printed from the Orange Pi's shared print queue: the printer reported it complete. **Not yet tried from the PC or the iPhone** |
| 3. Scan | Scan through the bridge | Full A4 scans at 100, 200 and 300 dpi work with a test script on a Mac. The Orange Pi scans at 100 and 300 dpi, also through the owner's scan web page |
| 4. Harden | Firmware updates over Wi-Fi, recovery testing | Updates over Wi-Fi work, and the bridge goes back by itself when new firmware fails. Other recovery tests not started |

The next thing to prove is printing through the Orange Pi from the PC and the
iPhone.

## What to do next

1. Wire the board to the printer: [docs/hardware.md](docs/hardware.md)
2. Build, flash and check: [docs/bring-up.md](docs/bring-up.md)
3. Optional, any time: the cable check in [host/README.md](host/README.md)

## Good to know

- **iPhone printing** goes through AirPrint on the Orange Pi.
- **iPhone scanning** has no built-in equivalent: iOS has no network-scanner
  feature. It will work through a scan web page on the Orange Pi, or a
  scanner app. Windows and macOS have built-in network scanning.
- The Wi-Fi name and password are typed into a file that git ignores. They
  are built into the firmware and never enter this repository.
- **Updates** go over Wi-Fi after the first flash by cable
  ([docs/bring-up.md](docs/bring-up.md#7-updating-over-wi-fi)). Only the
  computer that holds the update key can send them.
- No Brother software is used anywhere.

## What is in here

| Path | What it is |
|---|---|
| `firmware/` | The ESP32 firmware (ESP-IDF v5.5.7) |
| `firmware/components/bridge_core/` | The logic that needs no hardware: reading USB descriptions, building the status report, passing HTTP to the printer |
| `firmware/update.sh` | Sends new firmware to the bridge over Wi-Fi |
| `firmware/test_host/` | Tests for that logic. They run on a PC |
| `firmware/main/` | Wi-Fi, USB, the print port, the status page and updates |
| `host/` | Setup script for the Orange Pi, with its own tests |
| `docs/hardware.md` | Parts and wiring |
| `docs/bring-up.md` | Build, flash, and what to check |
| `docs/superpowers/specs/` | The design, including what is not yet proven |
| `docs/superpowers/plans/` | The build plan for this first step |
| `.github/workflows/build.yml` | Builds and tests everything on every pull request |

## Running the tests

On any Linux or macOS computer with CMake and a C compiler:

```
cmake -S firmware/test_host -B build/test_host
cmake --build build/test_host
ctest --test-dir build/test_host --output-on-failure
host/test-setup-orangepi.sh
```
