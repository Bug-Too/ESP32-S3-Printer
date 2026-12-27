#!/usr/bin/env bash
#
# Sets up the Orange Pi (or any Debian or Ubuntu family computer) to print
# and scan through the printer bridge.
#
# Only 'replace-cable' and 'check' have been run on a real Orange Pi so far.
# Read host/README.md first.
#
# It never changes or removes a print queue that already exists, and it never
# installs ipp-usb: only the packages listed below, not the extras they recommend.

set -euo pipefail

BRIDGE_HOST="${BRIDGE_HOST:-printer-bridge.local}"
BRIDGE_PORT="${BRIDGE_PORT:-631}"
QUEUE="${QUEUE:-DCP-T220-bridge}"
SANE_CONF_DIR="${SANE_CONF_DIR:-/etc/sane.d}"
SYSTEMD_DIR="${SYSTEMD_DIR:-/etc/systemd/system}"

CABLE_UNIT=printer-bridge-cable
CABLE_PORT=60000 # where ipp-usb offers a printer that is plugged in by USB

PACKAGES=(cups cups-filters avahi-daemon libnss-mdns sane-utils sane-airscan curl)

usage() {
    cat <<USAGE
Usage: $(basename "$0") <command>

Commands:
  packages   install the printing and scanning software (needs sudo)
  printer    add the print queue "$QUEUE" and share it (needs sudo)
  scanner    tell the scanning software where the scanner is (needs sudo)
  replace-cable
             for a computer that used the printer over USB with ipp-usb: passes
             localhost:$CABLE_PORT on to the bridge, so everything that worked over
             the cable keeps working unchanged (needs sudo)
  check      show what the bridge, the print queue and the scanner report

Settings, as environment variables:
  BRIDGE_HOST   where the bridge is        (now: $BRIDGE_HOST)
  BRIDGE_PORT   its print and scan port    (now: $BRIDGE_PORT)
  QUEUE         name of the print queue    (now: $QUEUE)

Example: sudo QUEUE=Kitchen-printer $0 printer
USAGE
}

die() { # exit code, message
    local code=$1
    shift
    echo "$*" >&2
    exit "$code"
}

have() { command -v "$1" >/dev/null 2>&1; }

need_root() {
    if [ "$(id -u)" -ne 0 ]; then
        die 1 "This command changes system settings. Run it with sudo."
    fi
}

# The settings end up in addresses and in a file name, so only plain values are accepted.
check_settings() {
    local plain_name='^[A-Za-z0-9][A-Za-z0-9._-]*$'
    [[ $QUEUE =~ $plain_name ]] ||
        die 2 "QUEUE may only contain letters, digits, dots, dashes and underscores. Got: $QUEUE"
    [[ $BRIDGE_HOST =~ $plain_name ]] ||
        die 2 "BRIDGE_HOST must be a plain host name or IP address. Got: $BRIDGE_HOST"
    [[ $BRIDGE_PORT =~ ^[0-9]+$ ]] && [ "$BRIDGE_PORT" -ge 1 ] && [ "$BRIDGE_PORT" -le 65535 ] ||
        die 2 "BRIDGE_PORT must be a number from 1 to 65535. Got: $BRIDGE_PORT"
}

# True during the cable check, where a program on this computer stands in for the bridge.
bridge_is_this_computer() {
    [ "$BRIDGE_HOST" = "localhost" ] || [ "$BRIDGE_HOST" = "127.0.0.1" ]
}

# Prints the address an existing queue points at. Prints nothing when there is no such queue.
queue_address() {
    LC_ALL=C lpstat -v "$QUEUE" 2>/dev/null | sed -n "s/^device for ${QUEUE}: //p" || true
}

cmd_packages() {
    need_root
    have apt-get || die 1 "apt-get was not found. This script is for Debian and Ubuntu family systems."
    export DEBIAN_FRONTEND=noninteractive
    apt-get update
    # Three of these packages recommend ipp-usb, which would take over the
    # printer's USB port on this computer. Recommended extras are left out.
    apt-get install -y --no-install-recommends "${PACKAGES[@]}"
    echo "Installed: ${PACKAGES[*]}"
    report_ipp_usb
}

cmd_printer() {
    need_root
    have lpadmin || die 1 "The printing software is not installed. Run the 'packages' command first."

    local existing
    existing="$(queue_address)"
    if [ -n "$existing" ] && [ "$existing" != "$PRINT_ADDRESS" ]; then
        die 1 "A print queue named $QUEUE already exists and points at:
  $existing
Nothing was changed. Choose another name with QUEUE=..., or remove that queue yourself."
    fi

    # Lets the iPhone and PCs on the home network see this computer's shared printers.
    cupsctl --share-printers

    if [ -n "$existing" ]; then
        echo "The print queue $QUEUE already points at $PRINT_ADDRESS. Left as it is."
        return
    fi

    # "everywhere" is the generic driver. CUPS asks the printer what it can do,
    # so the printer must answer at this moment.
    if ! lpadmin -p "$QUEUE" -E -v "$PRINT_ADDRESS" -m everywhere -o printer-is-shared=true \
        -D "Brother DCP-T220 through $BRIDGE_HOST"; then
        die 1 "The print queue was not created. The printer must be switched on and
answering at $PRINT_ADDRESS when this runs. See host/README.md."
    fi
    echo "Created the print queue $QUEUE at $PRINT_ADDRESS and shared it."
}

cmd_scanner() {
    need_root
    [ -d "$SANE_CONF_DIR" ] ||
        die 1 "The scanning software is not installed. Run the 'packages' command first."

    local dir="$SANE_CONF_DIR/airscan.conf.d"
    local file="$dir/$QUEUE.conf"
    local draft
    mkdir -p "$dir"
    draft="$(mktemp "$dir/.$QUEUE.XXXXXX")"
    cat >"$draft" <<CONF
# Written by setup-orangepi.sh, which rewrites it on every run.
# Delete this file to make the scanner disappear again.
[devices]
"Brother DCP-T220 ($QUEUE)" = $SCAN_ADDRESS, eSCL
CONF
    chmod 644 "$draft"
    mv "$draft" "$file"
    echo "Wrote $file: the scanner is at $SCAN_ADDRESS"
}

cmd_replace-cable() {
    need_root
    have systemctl || die 1 "This command needs systemd."
    if bridge_is_this_computer; then
        die 1 "BRIDGE_HOST must be the bridge, not this computer."
    fi
    getent hosts "$BRIDGE_HOST" >/dev/null ||
        die 1 "This computer cannot find $BRIDGE_HOST. Run the 'packages' command first,
or give the bridge a fixed address in your router and use BRIDGE_HOST=<address>."

    cat >"$SYSTEMD_DIR/$CABLE_UNIT.socket" <<CONF
# Written by setup-orangepi.sh, which rewrites it on every run.
[Unit]
Description=Printer bridge in place of the printer's USB cable

[Socket]
ListenStream=127.0.0.1:$CABLE_PORT

[Install]
WantedBy=sockets.target
CONF
    cat >"$SYSTEMD_DIR/$CABLE_UNIT.service" <<CONF
# Written by setup-orangepi.sh, which rewrites it on every run.
[Unit]
Description=Printer bridge in place of the printer's USB cable
Requires=$CABLE_UNIT.socket
After=$CABLE_UNIT.socket network-online.target avahi-daemon.service

[Service]
DynamicUser=yes
ExecStart=/lib/systemd/systemd-socket-proxyd --exit-idle-time=60s $BRIDGE_HOST:$BRIDGE_PORT
CONF
    systemctl daemon-reload
    systemctl stop "$CABLE_UNIT.service"
    systemctl restart "$CABLE_UNIT.socket" ||
        die 1 "Port $CABLE_PORT could not be opened. If the printer is still plugged into this
computer, unplug it: ipp-usb uses the same port."
    systemctl enable "$CABLE_UNIT.socket"
    echo "localhost:$CABLE_PORT now leads to the printer through $BRIDGE_HOST."
}

report_cable() {
    [ -e "$SYSTEMD_DIR/$CABLE_UNIT.socket" ] || return 0
    echo "USB cable"
    if [ "$(systemctl is-active "$CABLE_UNIT.socket")" = active ]; then
        echo "  The bridge stands in for the printer's USB cable at localhost:$CABLE_PORT."
    else
        echo "  $CABLE_UNIT.socket is not running, so localhost:$CABLE_PORT does not reach the bridge."
    fi
}

report_bridge() {
    echo "Bridge"
    if bridge_is_this_computer; then
        echo "  Skipped: with BRIDGE_HOST=$BRIDGE_HOST this is the cable check, and there is no bridge."
        return
    fi
    if ! have curl; then
        echo "  Skipped: curl is not installed."
        return
    fi
    local status
    if ! status="$(curl -fsS --max-time 5 "$STATUS_ADDRESS" 2>/dev/null)"; then
        echo "  No answer from $STATUS_ADDRESS"
        echo "  Check that the bridge has power and is on the same network."
        return
    fi
    case "$status" in
    *'"printer":{"connected":false}'*)
        echo "  The bridge answers, but it sees no printer on its USB socket."
        ;;
    *'"printer":{"connected":true'*'"ipp_usb":true'*)
        echo "  The bridge answers and sees the printer. IPP over USB: yes"
        ;;
    *'"printer":{"connected":true'*)
        echo "  The bridge answers and sees a USB device. IPP over USB: no"
        ;;
    *)
        echo "  $STATUS_ADDRESS answered, but not like a printer bridge:"
        echo "  $status"
        ;;
    esac
}

# ipp-usb is only wanted for the cable check in host/README.md. This script never installs or removes it.
report_ipp_usb() {
    echo "ipp-usb"
    if ! have dpkg-query; then
        echo "  Skipped: cannot tell whether ipp-usb is installed (dpkg-query was not found)."
        return
    fi
    local state
    state="$(dpkg-query -W -f='${db:Status-Status}' ipp-usb 2>/dev/null)" || true
    if [ "$state" = "installed" ]; then
        echo "  ipp-usb is installed. While it runs, it takes over the printer's USB port
  when the printer is plugged into this computer. See host/README.md."
    else
        echo "  ipp-usb is not installed."
    fi
}

report_queue() {
    echo "Print queue"
    if ! have lpstat; then
        echo "  Skipped: lpstat is not installed."
        return
    fi
    local address
    address="$(queue_address)"
    if [ -z "$address" ]; then
        echo "  No print queue named $QUEUE."
    else
        echo "  $QUEUE points at $address"
    fi
}

report_scanners() {
    echo "Scanners"
    if ! have scanimage; then
        echo "  Skipped: scanimage is not installed."
        return
    fi
    local list
    list="$(scanimage -L 2>&1)" || true
    echo "  ${list//$'\n'/$'\n'  }"
}

cmd_check() {
    report_bridge
    report_queue
    report_cable
    report_scanners
    report_ipp_usb
}

if [ $# -ne 1 ]; then
    usage >&2
    exit 2
fi

case "$1" in
packages | printer | scanner | replace-cable | check) ;;
*)
    echo "Unknown command: $1" >&2
    usage >&2
    exit 2
    ;;
esac

check_settings
PRINT_ADDRESS="ipp://$BRIDGE_HOST:$BRIDGE_PORT/ipp/print"
SCAN_ADDRESS="http://$BRIDGE_HOST:$BRIDGE_PORT/eSCL"
STATUS_ADDRESS="http://$BRIDGE_HOST/status.json"

"cmd_$1"
