# Build, flash and check (steps 1 and 2)

**Seen on a real ESP32-S3 board:** building on a Mac, flashing, joining Wi-Fi,
the status page, and the print port's answers with no printer connected.
**Not seen yet:** anything that needs the printer connected to the bridge.
Those parts below say what should happen.

The firmware joins your Wi-Fi, notices the printer on USB, shows what the
printer offers on a status page, and passes print jobs on to it (port 631).

## 1. Install ESP-IDF v5.5.7

ESP-IDF is Espressif's toolkit for building ESP32 firmware. Use exactly
version v5.5.7.

It needs a few programs first. On Ubuntu or Debian:

```
sudo apt-get install git wget flex bison gperf python3 python3-pip python3-venv cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0
```

On macOS, with Homebrew (if macOS offers to install the "command line
developer tools", accept):

```
brew install cmake ninja dfu-util
```

Then, on Linux or macOS:

```
mkdir -p ~/esp
cd ~/esp
git clone -b v5.5.7 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3,esp32s2
```

Then, in every new terminal before you build:

```
. ~/esp/esp-idf/export.sh
```

On Windows, use Espressif's installer and pick v5.5.7. Espressif's own
instructions are linked from
<https://github.com/espressif/esp-idf/tree/v5.5.7#setting-up-esp-idf>.

## 2. Put in your Wi-Fi

From the top folder of this repository:

```
cp firmware/sdkconfig.defaults.local.example firmware/sdkconfig.defaults.local
```

Open `firmware/sdkconfig.defaults.local` and type your Wi-Fi name and
password between the quotes. The ESP32 only joins 2.4 GHz Wi-Fi.

Two characters need care. If the name or password contains a double quote,
type it as `\"`. If it contains a backslash, type it as `\\`. Without that,
the build does not complain: it quietly shortens or empties the value, and
the bridge then fails to join. Everything else, including spaces, `$`, `#`
and non-English letters, is typed as it is.

Git ignores this file, so the password stays on your computer. It is built
into the firmware.

**If you change this file later**, delete `firmware/sdkconfig` and build
again. Otherwise the old values stay in use.

### The update key (optional)

To send later firmware over Wi-Fi instead of the cable, run this once before
you build:

```
firmware/update.sh key
```

It needs a Mac or Linux. It makes `firmware/update_private_key.pem`, which
stays on this computer, and `firmware/update_public_key.txt`, which is built
into the firmware. Git ignores both. Without a key, updates over Wi-Fi are off.

## 3. Build and flash

Wire the board first: [hardware.md](hardware.md). Connect the board's "UART"
socket to your computer.

For an ESP32-S3:

```
idf.py -C firmware build
idf.py -C firmware flash monitor
```

For an ESP32-S2, run this once before the two commands above:

```
idf.py -C firmware set-target esp32s2
```

`flash` finds the serial port by itself. If it picks the wrong one, name it:
`idf.py -C firmware -p /dev/ttyUSB0 flash monitor` (on Windows, `-p COM5`).
Leave the log view with `Ctrl+]`.

The first build downloads one extra component (mDNS) and takes a few minutes.

## 4. What you should see

In the serial log, in roughly this order:

```
bridge: Printer bridge <version> starting
usb: Waiting for a USB device
wifi: Joining Wi-Fi "<your Wi-Fi name>"
status: Status page ready on port 80
print: Print port ready on port 631
wifi: Connected. Status page: http://printer-bridge.local/ or http://192.168.x.x/
usb: USB device found: 04f9:0474 "Brother" "DCP-T220", full speed, 5 interface(s). IPP over USB: yes
usb: Ready to print
```

The number of interfaces may differ. The last two lines appear once the printer
is switched on and plugged in.

Real lines start with a letter and a time, for example
`I (1234) wifi: Joining Wi-Fi "..."`, and ESP-IDF's own lines appear in
between. Lines that start with `E` are errors and `W` are warnings.

Then open <http://printer-bridge.local/> on a phone or computer on the same
Wi-Fi. If the name does not work, use the IP address from the log. The page
should show the chain "You, Wi-Fi, Bridge, USB, Printer" with both links
solid, and the line **IPP over USB: yes**.

The page has no password. Anyone on your Wi-Fi can read it. Changing the
firmware is different: that needs your update key (section 7).

## 5. Checks

Please try each one and note what happened.

- [ ] **Printer found.** With the printer on and plugged in, the page shows
      its name and "IPP over USB: yes".
- [ ] **Printer switched off.** Switch the printer off, or pull its USB
      cable. Within a few seconds the page says "No printer found". The
      bridge must not restart: the "running for" time at the bottom keeps
      counting, and the log shows `USB device removed` with no new
      `starting` line. Switch the printer on again: it is found again.
- [ ] **Wi-Fi missing.** Switch your Wi-Fi router off and restart the board.
      The serial log should show `Not connected to Wi-Fi ... Trying again in
      1 s`, with the wait doubling up to 30 s, and still report the printer.
      No restart loop. Switch the router back on: the bridge connects by
      itself within about half a minute.
- [ ] **Wrong password** (optional, needs a rebuild). The log should say
      `the Wi-Fi refused the bridge. Check the password` and keep trying.
      Some routers make it say `no Wi-Fi with that name was found` on some
      attempts instead.
- [ ] **Wi-Fi name never set** (optional, needs a rebuild: delete both
      `firmware/sdkconfig.defaults.local` and `firmware/sdkconfig` first).
      The log should say `The Wi-Fi name is not set`, the bridge should not
      restart, and the printer should still be reported in the serial log.
- [ ] **Something else plugged in.** Plug a USB stick in place of the
      printer. The page should show it, with "IPP over USB: no".

### Printing

Do these once "Printer found" works.

- [ ] **The printer answers through the bridge.** From a Mac or the Orange Pi
      (nothing is printed):
      `ipptool -tv ipp://printer-bridge.local/ipp/print get-printer-attributes.test`
      It should list the printer's name and formats and end with `PASS`.
- [ ] **One page.** Set up the queue with `host/setup-orangepi.sh`
      ([host/README.md](../host/README.md)) and print a text page. `/log.txt`
      shows `Passed ... bytes to the printer. It answered HTTP 200`.
- [ ] **A long document**, 10 pages or more, comes out complete.
- [ ] **Out of paper.** Print two pages with one sheet loaded. The job waits.
      Add paper: it continues by itself.
- [ ] **Unplugged in the middle.** Pull the printer's USB cable during a job.
      The print queue shows an error, not "completed". Plug it in again: the
      next job prints without restarting the bridge.
- [ ] **Cancelled in the middle.** Cancel a long job on the computer. The next
      job prints normally.

## 6. What to send back

Whether it worked or not, send me these two, saved from the browser:

- <http://printer-bridge.local/status.json>
- <http://printer-bridge.local/log.txt>

They contain your Wi-Fi name, the bridge's IP address and the printer's
serial number. They do not contain the Wi-Fi password.

If the status page never appears, send the serial log from the terminal
instead, and the name of your board.

## 7. Updating over Wi-Fi

This works once firmware built with your update key (section 2) has been
flashed by cable. If the bridge was flashed before you made the key, flash it
by cable once more: that also replaces the part that starts the firmware,
which cannot be done over Wi-Fi.

```
idf.py -C firmware build
firmware/update.sh send
```

It takes about a minute and ends with `Done. The bridge runs the new firmware.`

- **Not during a job.** The bridge refuses while it is passing something to the
  printer. It cannot see the pause between two parts of a scan or a print job,
  so wait until the printer is done. Printing waits or fails during an update.
- **If the transfer breaks off**, the bridge keeps its firmware. Send it again.
- **If the new firmware does not work**, the bridge goes back to the one
  before. The new firmware has 3 minutes to join Wi-Fi and stay on it for 15
  seconds. A crash or a power cut before that also sends it back. It only
  checks that the bridge can be reached, not that printing works.
- **Keep the router on** during an update. Without Wi-Fi, good firmware is
  sent back too.
- **Wi-Fi name or password changed?** The bridge must still be on the old Wi-Fi
  to receive the new settings. If it is not, use the cable.
- **Keep the key.** Whoever has `update_private_key.pem` can replace the
  firmware. If you lose it, make a new one and flash once by cable.

If `printer-bridge.local` does not work, name the address:
`BRIDGE_HOST=192.168.x.x firmware/update.sh send`

## If something goes wrong

| What you see | Likely cause |
|---|---|
| `The Wi-Fi name is not set` in the log | No `sdkconfig.defaults.local`, or it was changed after the first build. Delete `firmware/sdkconfig`, then build and flash again. |
| `no Wi-Fi with that name was found` | Misspelt name, the Wi-Fi is 5 GHz only, or the bridge is too far away. A wrong or missing password can also show up like this. |
| `the Wi-Fi was found, but its security type does not fit` | The name is right. Check the password. Leave it empty only for a Wi-Fi that has none. |
| `the Wi-Fi was found, but its signal is too weak` | Move the bridge closer to the router. |
| `the Wi-Fi refused the bridge` | Wrong password. A `"` or `\` in it must be typed as `\"` or `\\` (section 2). |
| `the Wi-Fi signal was lost` | It was connected and the signal went away. It keeps trying by itself. |
| Wi-Fi fine, but the page says "No printer found", and `/log.txt` has no `usb:` line after `Waiting for a USB device` | The bridge sees nothing on USB. The printer is off, or it gets no 5 V on its USB cable. See the 5 V rule in [hardware.md](hardware.md). |
| "No printer found", and `/log.txt` has lines starting with `E` that mention `ENUM` or `HUB` | The bridge noticed the printer but could not talk to it. Most often the two data wires (D+ and D-) are swapped, or a wire is loose. Fix the wiring, then unplug the printer's USB cable and plug it in again: the bridge does not retry by itself. |
| "No printer found" after the printer was switched off and on | Unplug the printer's USB cable from the bridge and plug it in again. If that is needed every time, tell me. |
| "IPP over USB: no" with the printer plugged in | The printer does not offer what the bridge needs. Send me `/status.json`; the design has a fallback. |
| "IPP over USB: not in the part that was read" | The printer has more than one USB configuration and the bridge read only the one in use. Not a final no. Send me `/status.json`. |
| `HTTP 503` or "The printer is not connected to the bridge" when printing | The bridge does not see the printer. See the "No printer found" rows above. |
| A scan started right after another one waits about 10 seconds and fails with error 500 | The printer refuses it while it finishes the scan before. Start it again. |
| The bridge sees the printer, but requests hang without an answer | The printer may be stuck on a half-received request, for example after the bridge lost power during a job. Switch the printer off and on. |
| `The printer did not accept interface` in the log | The printer is there but refused the print channel. Send me `/log.txt`. |
| `Updates over Wi-Fi are off` | The firmware was built without an update key. See section 2, then build and flash by cable. |
| `The signature is wrong or too old` when updating | The bridge was flashed with a different key, or another computer asked for an update at the same moment. Try once more, then flash by cable. |
| `The new firmware did not work` when updating | It crashed or did not reach Wi-Fi, and the old firmware runs again. The serial log of the new firmware shows why. |
| `printer-bridge.local` does not open | Use the IP address from the log. Some networks block `.local` names. |
