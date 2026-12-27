# Orange Pi setup

`setup-orangepi.sh` prepares the Orange Pi 5 (or any Debian or Ubuntu family
computer) to print and scan through the printer bridge.

`replace-cable` and `check` have been run on the owner's Orange Pi 5 (Ubuntu
22.04). **`packages`, `printer` and `scanner` have not been run on a real
Orange Pi yet.** Their logic is only tested against stand-ins for the system
tools (`host/test-setup-orangepi.sh`), which is not the same thing.

## Which way to go

- **The printer was on this computer's USB before, with `ipp-usb`:** use
  `replace-cable`. The print queue, the scanner and any program that used them
  stay as they are.
- **A computer that never had the printer:** use `packages`, `printer` and
  `scanner`.

## Commands

Run these from the top folder of this repository.

| Command | What it does | Needs sudo |
|---|---|---|
| `host/setup-orangepi.sh packages` | Installs CUPS, Avahi, SANE, `sane-airscan` and `curl` with `apt-get`, without the extras those packages recommend. | yes |
| `host/setup-orangepi.sh printer` | Turns on printer sharing in CUPS and adds a print queue that points at the bridge. | yes |
| `host/setup-orangepi.sh scanner` | Tells the scanning software where the scanner is. | yes |
| `host/setup-orangepi.sh replace-cable` | Passes `localhost:60000`, where `ipp-usb` offers a printer on USB, on to the bridge. | yes |
| `host/setup-orangepi.sh check` | Shows what the bridge, the print queue and the scanner report, and whether `ipp-usb` is installed. Changes nothing. | no |

Settings are environment variables:

| Setting | Default | Meaning |
|---|---|---|
| `BRIDGE_HOST` | `printer-bridge.local` | Where the bridge is. An IP address works too. |
| `BRIDGE_PORT` | `631` | The bridge's print and scan port. |
| `QUEUE` | `DCP-T220-bridge` | Name of the print queue. |

With sudo, put the settings after `sudo`:

```
sudo QUEUE=Hallway-printer host/setup-orangepi.sh printer
```

## What it changes, and what it never does

- `packages` installs software, with `apt-get install --no-install-recommends`.
  Three of the packages recommend `ipp-usb`, and a plain install would bring
  it in. `ipp-usb` takes over the printer's USB port on this computer, which
  can stop a print queue you already have, so the recommended extras are
  left out.
- `printer` runs `cupsctl --share-printers`, so printers you have marked as
  shared become visible on your home network. It then adds one new queue.
- `scanner` writes one file: `/etc/sane.d/airscan.conf.d/<QUEUE>.conf`.
- `replace-cable` writes `printer-bridge-cable.socket` and
  `printer-bridge-cable.service` in `/etc/systemd/system`, and starts the
  socket now and at every boot. It needs `libnss-mdns` to find
  `printer-bridge.local` (one of the `packages`).

It never changes or removes a print queue that already exists. If the name is
taken by a queue that points somewhere else, it stops and changes nothing.
It never installs `ipp-usb` and it never installs Brother software.

If `ipp-usb` was on the computer already, the script leaves it alone.
`packages` and `check` end with a line that says either "ipp-usb is
installed" or "ipp-usb is not installed", so you know where you stand.

To go back from `replace-cable` to the USB cable:
`sudo systemctl disable --now printer-bridge-cable.socket printer-bridge-cable.service`,
then plug the printer into this computer. Do this first: `ipp-usb` picks another
port when 60000 is taken.

To undo the rest: remove the queue with `sudo lpadmin -x <QUEUE>` and delete the
scanner file. Printer sharing stays on and the packages stay installed.
`sudo cupsctl --no-share-printers` turns sharing off for every printer on
this computer, so use it only if nothing was shared before.

## When each command is useful

The bridge firmware is built in steps (see the design document).

| Firmware step | What works on the Orange Pi |
|---|---|
| 1, Detect | `packages` and `check`. `check` shows whether the bridge sees the printer. |
| 2, Print (this is where the firmware is now; a page was printed from the Orange Pi with `replace-cable`) | `printer`. It needs the printer switched on and answering through the bridge at that moment. |
| 3, Scan | `scanner`, then `scanimage -L` lists the scanner. |

Until the bridge sees the printer (`check` says so), it answers port 631 with
"The printer is not connected to the bridge", so `printer` fails with a
message.

Scanning from the iPhone and from Windows or macOS needs two more programs on
the Orange Pi (a scan web page, and AirSane). They come with step 3 and are
not part of this script yet.

## Optional: check over the cable first

You can prove the Orange Pi half before the bridge can print or scan, with the
printer still on its USB cable. The Linux program `ipp-usb` stands in for the
bridge. It answers four open questions at once: whether your printer really
offers IPP over USB, whether scanning works that way, whether the generic
driver prints well, and whether your Orange Pi's system has the packages.

> **Read this before you start.** While `ipp-usb` is installed it takes over
> the printer's USB connection. A print queue that uses Brother's own driver
> over USB can stop working until you remove `ipp-usb` again. The last step
> below removes it.

1. Install the software, then `ipp-usb`:

   ```
   sudo host/setup-orangepi.sh packages
   sudo apt-get install -y ipp-usb
   ```

2. Plug the printer into the Orange Pi by USB and switch it on. Check that
   `ipp-usb` found it:

   ```
   curl -s http://localhost:60000/eSCL/ScannerCapabilities | head
   ```

   You should see some XML. If nothing answers, look in
   `/var/log/ipp-usb/main.log` for the port it chose and use that number in
   place of `60000` below.

3. Point the script at `ipp-usb`:

   ```
   sudo BRIDGE_HOST=localhost BRIDGE_PORT=60000 QUEUE=DCP-T220-cable host/setup-orangepi.sh printer
   sudo BRIDGE_HOST=localhost BRIDGE_PORT=60000 QUEUE=DCP-T220-cable host/setup-orangepi.sh scanner
   BRIDGE_HOST=localhost BRIDGE_PORT=60000 QUEUE=DCP-T220-cable host/setup-orangepi.sh check
   ```

4. Test print:

   ```
   echo "Hello from the Orange Pi" | lp -d DCP-T220-cable
   ```

   Then print a photo or a PDF with `lp -d DCP-T220-cable yourfile.pdf` and
   look at the quality. The iPhone should also list the printer under
   AirPrint.

5. Test scan. Put a page on the glass, then:

   ```
   scanimage -L
   ```

   Copy the device name from the line that mentions `DCP-T220-cable` (it
   starts with `airscan:`) into the next command. The scanner may be listed
   twice, because `ipp-usb` also announces it by itself.

   ```
   scanimage -d "airscan:e0:Brother DCP-T220 (DCP-T220-cable)" --format=png --resolution 300 -o test-scan.png
   ```

6. Undo it all:

   ```
   sudo lpadmin -x DCP-T220-cable
   sudo rm /etc/sane.d/airscan.conf.d/DCP-T220-cable.conf
   sudo apt-get remove -y ipp-usb
   ```

   Then unplug the printer's USB cable and plug it in again, so your old
   print queue gets the printer back. Printer sharing stays on and the
   packages from step 1 stay installed. `host/setup-orangepi.sh check`
   should now end with "ipp-usb is not installed".

If the test print and the test scan both work, the Orange Pi half is proven,
and the bridge only has to carry the same traffic over Wi-Fi. If one of them
fails here, the bridge cannot fix it: note what happened and see the
fallbacks in the design document.

## Testing the script itself

```
host/test-setup-orangepi.sh
```

This runs every command against stand-ins that only record how they were
called. It needs no root and changes nothing.
