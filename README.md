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

**Step 1 of 4. The firmware compiles. Nothing in this repository has been run
on real hardware yet.**

| Step | What it adds | State |
|---|---|---|
| 0. Cable check (optional) | Proves the Orange Pi half with the printer still on its cable | Instructions written, in [host/README.md](host/README.md) |
| 1. Detect | The bridge joins Wi-Fi, notices the printer, and shows what it supports on a status page | Written, compiles for ESP32-S3 and ESP32-S2, **not yet tried on a board** |
| 2. Print | Print through the bridge from the PC and the iPhone | Not started |
| 3. Scan | Scan through the bridge | Not started |
| 4. Harden | Firmware updates over Wi-Fi, recovery testing | Not started |

Step 1 is the cheap test of the whole idea: it shows, on your own printer,
whether the printer offers the connection the bridge needs (called "IPP over
USB") and whether it talks to the ESP32 at all.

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
- No Brother software is used anywhere.

## What is in here

| Path | What it is |
|---|---|
| `firmware/` | The ESP32 firmware (ESP-IDF v5.5.7) |
| `firmware/components/bridge_core/` | The logic that needs no hardware: reading USB descriptions, building the status report |
| `firmware/test_host/` | Tests for that logic. They run on a PC |
| `firmware/main/` | Wi-Fi, USB and the status page |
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
