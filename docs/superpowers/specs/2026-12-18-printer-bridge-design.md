# Wireless bridge for the Brother DCP-T220: design

Date: 18 December 2026
Status: approved by the owner on 18 December 2026

## What this is for

The Brother DCP-T220 has only a USB port. Today it has to sit within cable
reach of the Orange Pi 5. The owner wants to move the printer out of the room
with no cable back, and still print and scan as before.

An ESP32-S3 board sits next to the printer, plugs into its USB port, and links
it to the Orange Pi 5 over Wi-Fi.

## Goals

- Print from the iPhone with AirPrint, through the Orange Pi.
- Print from a PC or laptop with IPP, through the Orange Pi.
- Scan from the iPhone and the PC, through the Orange Pi.
- The bridge recovers by itself after a Wi-Fi drop, a printer power-cycle or a
  power cut. Nobody has to restart it.
- No Brother software is needed on the Orange Pi.
- Everything can be set up again from this repository: flash the firmware,
  run one script on the Orange Pi.

## Not goals

- Printing or scanning from outside the home network.
- Phones printing straight to the bridge without the Orange Pi.
- The printer's own buttons starting a scan to a computer.
- Supporting other printer models. The design happens to suit other printers
  that speak IPP over USB, but only the DCP-T220 is tested.
- Encryption or passwords on the link between the Orange Pi and the bridge.
  It is plain HTTP on the home network, like most network printers.
- Faster-than-cable speed. See Constraints.

## What would make this a failure even if it works

- Needing Brother's Intel-only drivers, or an emulator, on the Orange Pi.
- A bridge that needs a manual restart after a hiccup.
- A print job that is cut off part-way with no error shown anywhere.
- The Wi-Fi password, or any other secret, committed to git.

## Constraints

- **USB speed.** The ESP32-S3's USB port runs at 12 Mbit/s ("full speed").
  The printer supports the faster 480 Mbit/s but falls back. Expect about
  1 MB/s at best. Documents are fine. High-resolution photo scans are slow.
- **USB power pin.** The printer has its own mains power, but it only notices
  a computer when it sees 5 V on the USB cable. Many ESP32-S3 boards do not
  put 5 V on their USB socket, so the wiring has to supply it.
  See `docs/hardware.md`.
- **One USB port, two jobs.** The ESP32-S3's USB pins (GPIO19 and GPIO20) talk
  to the printer. Flashing and serial logs must use the board's other port
  (the UART one). Boards with a single USB socket need the printer unplugged
  to flash.
- **iPhone formats.** The printer does not offer the AirPrint data formats
  itself (one report). CUPS on the Orange Pi must convert jobs. This is why
  the Orange Pi stays in the path.
- **ARM.** The Orange Pi 5 is an ARM64 computer. Brother's Linux drivers are
  Intel-only.
- **USB host software limits.** ESP-IDF's USB host library uses one
  configuration of the device and only asynchronous transfers.
- **One job at a time.** It is one printer with one scan bed.

## Approaches considered

1. **HTTP pass-through of IPP over USB (chosen).** The printer already speaks
   IPP (printing) and eSCL (scanning) as HTTP carried over its USB cable.
   The bridge copies that HTTP traffic between Wi-Fi and USB. It is simple
   byte copying, it tolerates Wi-Fi delays, and it needs no Brother drivers.
   It only works because this printer supports IPP over USB.
2. **Wireless USB cable (USB/IP).** The bridge tunnels the whole USB
   connection, and the Orange Pi sees the printer as if plugged in. It works
   with any printer. It is sensitive to Wi-Fi delays, the ESP32 code that
   exists for it is proof-of-concept only, and on this Orange Pi the software
   on the far end would be the same IPP-over-USB software anyway.
3. **Port 9100 for printing plus a hand-written scan path.** This was the
   first diagram. Port 9100 only carries print data one way. Scanning would
   need Brother's private scan protocol and Brother's Intel-only print driver.
4. **A small Linux board next to the printer** (for example a Pi Zero 2 W).
   Stock software, no firmware to write. The owner asked for an ESP32, so this
   stays as the fallback if the ESP32 route fails.

The owner picked approach 1 on 18 December 2026. Approach 2 is the fallback
that still uses the ESP32.

## How it works

```mermaid
flowchart TD
    A[iPhone] <-->|AirPrint to print, web page or app to scan| C
    B[PC / Laptop] <-->|IPP to print, eSCL or web page to scan| C
    subgraph C[Orange Pi 5 - stays in the room]
        C1[CUPS: print queue, converts jobs]
        C2[Scanner sharing]
    end
    C <-->|Wi-Fi, plain HTTP on port 631: IPP print + eSCL scan| E[ESP32-S3 bridge - next to the printer]
    E <-->|short USB cable: IPP over USB| F[Brother DCP-T220 - outside the room]
```

### The bridge (ESP32-S3 firmware)

- Joins the home Wi-Fi and announces itself as `printer-bridge.local`.
- Acts as the USB host for the printer. It finds the printer's IPP-over-USB
  interfaces. These are USB interfaces with class 7, subclass 1, protocol 4,
  each with one bulk-in and one bulk-out endpoint.
- **Pass-through, port 631.** Each TCP connection on port 631 is tied to one
  of those USB interfaces. Bytes from the network go out the bulk-out
  endpoint, and bytes from the bulk-in endpoint go back to the network.
  The bridge does not interpret print or scan data. It relabels one request, the
  start of a scan (see "Not yet proven").
  - Printing: `ipp://printer-bridge.local/ipp/print`
  - Scanning: `http://printer-bridge.local:631/eSCL`
- **Status page, port 80.** `http://printer-bridge.local/` shows whether the
  printer is connected, what it reports about itself, Wi-Fi signal and uptime.
  `http://printer-bridge.local/status.json` gives the same as JSON, including
  the printer's raw USB description. `http://printer-bridge.local/log.txt`
  gives the bridge's recent log. The person writing the firmware is not at the
  hardware, and some boards have no serial port free while the printer is
  plugged in, so the bridge has to explain itself over Wi-Fi.
- Reconnects to Wi-Fi forever, with a growing delay between tries.
- Handles the printer being switched off, switched on or re-plugged at any
  time.
- Takes firmware updates over Wi-Fi (`/update` on port 80), signed by the
  owner. Goes back by itself when the new firmware cannot be reached.

### The Orange Pi

- **Printing.** A CUPS queue named `DCP-T220-bridge` points at
  `ipp://printer-bridge.local/ipp/print` and uses the generic
  "IPP Everywhere" driver. CUPS shares the queue, and Avahi announces it, so
  the iPhone sees an AirPrint printer and the PC can add it over IPP.
- **Scanning.** `sane-airscan` is told about the scanner at
  `http://printer-bridge.local:631/eSCL`. On top of that:
  - a scan web page on the Orange Pi, usable from any browser, including the
    iPhone;
  - AirSane, which re-shares the scanner as a network scanner for Windows
    10/11, macOS and iPhone scanner apps.

The setup script never changes or removes a print queue that already exists.
It adds its own queue, named `DCP-T220-bridge`, next to whatever is there, so
printing that works today keeps working until the owner switches over.

### What the owner sees

- A small box by the printer, powered from a phone charger, with a short USB
  cable to the printer.
- On the iPhone: the printer appears in the normal Print menu.
- On the PC: an IPP printer served by the Orange Pi.
- Scanning: a web page on the Orange Pi with a Scan button. Windows and macOS
  can also use their built-in scanner tools.
- `http://printer-bridge.local/` when something looks wrong.

### Correction to what was said during design

During the design conversation the owner was told the scanner "shows up on the
iPhone as a network scanner". That is wrong for the iPhone. iOS has no
built-in network scanner feature. The iPhone scans through the web page, or
through a free scanner app that speaks eSCL. Windows 10/11 and macOS do have
built-in support.

## Build order

0. **Check over the cable.** Before any ESP32 work matters, the owner can
   prove the Orange Pi half with the printer still on its cable, using the
   Linux `ipp-usb` program in place of the bridge. This settles four open
   points at once: IPP over USB, scanning, print quality with the generic
   driver, and the Orange Pi's OS. If printing or scanning fails here, the
   ESP32 cannot fix it. This step is optional and reversible, but `ipp-usb`
   takes over the printer's USB connection while it is installed, so a print
   queue that uses Brother's driver over USB can stop working until `ipp-usb`
   is removed. `host/README.md` explains this before any command.
1. **Detect.** Firmware that joins Wi-Fi, detects the printer and reports what
   it supports on the status page. This confirms, on the owner's own printer,
   that IPP over USB is there and that the printer works with the ESP32's
   slower USB.
2. **Print.** The pass-through on port 631. CUPS queue on the Orange Pi.
   Print from the PC, then from the iPhone.
3. **Scan.** eSCL through the same pass-through. `sane-airscan` on the
   Orange Pi, tested with `scanimage`. Then the scan web page and AirSane.
4. **Harden.** Firmware updates over Wi-Fi, recovery testing, counters on the
   status page, troubleshooting notes.

After each step the owner sends back what the bring-up notes ask for (for
step 1: the contents of `/status.json` and `/log.txt`). The next step starts
from that evidence.

The first piece of work, "project setup", covers the repository layout, this
document, step 1, a first draft of the Orange Pi script, the wiring and
bring-up notes, and an automatic build check.

## Repository layout

```
firmware/     ESP-IDF project for the bridge
host/         Orange Pi setup script
docs/         wiring, bring-up, troubleshooting, this design
```

## Decisions made by the designer, not the owner

The owner approved the overall design. These details were filled in
afterwards and can be changed:

- **ESP-IDF v5.5.7**, not Arduino or PlatformIO. ESP-IDF has first-class USB
  host support, and in the 5.x line the USB host library ships inside ESP-IDF.
- **ESP32-S3 by default, ESP32-S2 also supported.** The request text said S2,
  while the repository name and the diagram say S3. The S3 has two cores and
  more memory, so it is the default. The firmware uses nothing that only one
  of them has, and the build check compiles it for both, so either board
  works.
- **Port 631 for the pass-through and port 80 for the status page.** 631 is
  the standard IPP port, so printer addresses need no port number. 80 means
  typing `printer-bridge.local` in a browser shows the status page.
- **Name `printer-bridge`.**
- **Wi-Fi name and password are set at build time** from a file that git
  ignores. The cost: the owner has to install ESP-IDF on a computer and build
  the firmware there, and ready-made firmware files from the build check
  cannot be flashed as they are. A phone-based setup screen would remove that
  cost and can be added if the owner prefers.
- **Flash layout with two firmware slots from the start**, sized for a board
  with 4 MB of flash or more, so updates over Wi-Fi need no re-partitioning.
- **Serial logs on the UART port**, because the USB pins are busy with the
  printer.
- **Generic "IPP Everywhere" driver in CUPS** as the first choice.
- **Debian or Ubuntu family on the Orange Pi** (Armbian, Orange Pi OS, Ubuntu,
  Debian) is assumed. The script uses `apt`.
- **scanservjs for the scan web page**, plus AirSane for built-in scanner
  tools. Either can be swapped in step 3.

## Left to the builder

- How the pass-through tracks where each HTTP request and reply ends, and when
  a USB interface is free for the next connection. Tracking them is required,
  not optional: one reference project found that an older Linux bridge that
  only copied bytes (`ippusbxd`) returned mixed-up scan replies on this
  printer.
- What happens when more connections arrive than the printer has
  IPP-over-USB interfaces. They should wait, not fail.
- Buffer sizes, task layout and timeouts.
- Whether the pass-through needs the fixes that the Linux `ipp-usb` program
  applies for awkward printers, such as rewriting the `Host` header.
- Whether the Orange Pi script builds scan tools from source or uses packages,
  depending on the OS release found.

## Decided in step 2 (25 December 2026)

- **One channel per request, not per connection.** A connection claims a USB
  channel only while a request is under way, so idle connections do not block
  others. Four connections are served at once; more wait.
- **Every message's end is tracked** (`http_framer`), so a reply never reaches
  the wrong request.
- **The printer never gets half a request.** Tried on the owner's DCP-T220 from
  a Mac: a request cut off inside its settings (the IPP attributes) left the
  channel silent, and later the other channel too. Selecting the interface
  setting again, clearing the endpoints, waiting 75 seconds and sending filler
  did not reliably free it; the USB printer reset request is refused. A request
  cut off later, in the document, worked again at once when filled up to its
  stated end (8 of 8, on questions with extra bytes, not on a print job). So:
  - nothing is sent until the whole body, or its first 4096 bytes, has arrived;
  - a job cut off after that is filled up with `0xff` (white in PWG raster) and
    the printer's reply is thrown away. Part of a page may still come out.
- **The sender of a cut-off job is never told it went well.** It gets an error
  or a closed connection.
- **A job cancelled while the printer is out of paper** keeps its channel until
  the printer takes data again or is unplugged.
- **Out of paper has no time limit.** The bridge waits as long as the sender does.
- **`Expect`, `Connection` and similar headers stop at the bridge.** `Host` is
  passed on unchanged.
- The bridge does not announce itself as a printer, so phones do not print to
  it directly.

## Not yet proven

Checked on the owner's printer (USB ID `04f9:0474`):

- **Over a Mac's USB port, 25 December 2026:** IPP over USB is there
  (interfaces 0 and 1, setting 1) and answers IPP and eSCL questions.
- **Through the ESP32-S3 at 12 Mbit/s, 27 December 2026:** the printer is
  found. Status, Validate-Job and scanner questions get correct answers, also
  six at once. After 12 cut-off requests and 3 broken ones, the next requests
  were answered at once every time. These were questions with extra bytes, not
  print jobs.
- **One A4 colour page, 300 dpi PWG raster, same day:** 512 KB passed in 1.3
  seconds and printed completely.
- **Scanning that page, same day:** A4 colour at 300 dpi arrived complete
  (308 KB JPEG, about 12 seconds).

**The printer ignores scan settings sent as `text/xml`.** With that
`Content-Type` it always returned 200 dpi, 1680 x 2195 pixels (the bottom of an
A4 page is missing), whatever was asked, even for a body that is not XML. With
`application/xml` it followed the resolution and size (100 and 300 dpi tried).
`sane-airscan` sends `text/xml`, so the bridge relabels it as `application/xml`
on `POST /eSCL/ScanJobs`. This is the one place where it changes what a request
says. With that, `text/xml` requests for 100, 200 and 300 dpi gave full A4 pages.

**A scan started right after another one can be refused.** The printer waits
about 10 seconds and answers 500 to `POST /eSCL/ScanJobs`. The next try works,
and so did scans started 12 seconds after the last. The bridge passes the 500 on.

Still open: cancelling a real print job or scan, 600 dpi, long jobs, and what
happens if the bridge loses power during a job (nothing can fill up the request
then).

The rest comes from other people's reports and is not yet tested on the owner's
printer:

- **Print quality with the generic driver.** Two reports use it. One project
  switched to Brother's driver without saying why. Step 0 lets the owner
  compare it with what they have today.
- **How the owner prints and scans today.** "As before" is not pinned down:
  which driver the current queue uses, how scans are made, and what the PC
  runs. If today's prints come from Brother's driver, the generic driver may
  look different.
- **Who flashes and tests.** Assumed to be the owner, on their own computer.
- **Which OS the Orange Pi runs.**

## References

- DCP-T220 print and scan on ARM64: https://github.com/agoy507/Armbian_dcpt220
- DCP-T220 driverless printing: https://github.com/aqsede/cups-server-docker
- DCP-T220 on a Raspberry Pi:
  https://github.com/biplobsd/biplobsd.github.io/blob/data/blogs/use-your-brother-printer-on-lan-by-raspberry-pi.md
- `ipp-usb`, the Linux program that does the same pass-through:
  https://github.com/OpenPrinting/ipp-usb
- AirSane: https://github.com/SimulPiscator/AirSane
- ESP-IDF USB host library:
  https://docs.espressif.com/projects/esp-idf/en/v5.5.7/esp32s3/api-reference/peripherals/usb_host.html

## Decided for updates over Wi-Fi (27 December 2026)

- **A signature, not a password.** The link is plain HTTP, so a password could
  be read on the network, and any secret built into the firmware could be read
  from it. The owner's computer signs instead (ECDSA, P-256) and the bridge
  holds only the public key.
- **Each signature works once.** It covers the file's SHA-256 and a number the
  bridge hands out for one use within 5 minutes, so a recorded update cannot be
  sent again to bring back old firmware.
- **New firmware runs on trial.** ESP-IDF's rollback keeps the old firmware
  until the new one has been on Wi-Fi, ready to take another update, for 15
  seconds. After 3 minutes without that, or any restart, the old one runs.
- **Pushed from the computer, not fetched by the bridge.** The firmware
  contains the Wi-Fi password, so it must not be put on a public server.
- **The file is not encrypted on its way.** Someone who can already read the
  home network's traffic could read the Wi-Fi password from it. Accepted for
  now: it is the password of the network they are on.
