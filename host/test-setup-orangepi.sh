#!/usr/bin/env bash
#
# Tests for setup-orangepi.sh.
#
# Every system tool the script would call (apt-get, lpadmin, cupsctl, ...) is
# replaced by a stand-in that only records how it was called, so this changes
# nothing on the machine it runs on and needs no root.
#
# Run: host/test-setup-orangepi.sh

set -uo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SCRIPT="$HERE/setup-orangepi.sh"
BASH_BIN="$(command -v bash)"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
FAKE="$WORK/fake"   # stand-ins for system tools
BASE="$WORK/base"   # the few ordinary tools the script may use
CALLS="$WORK/calls" # one line per stand-in call
SANE="$WORK/sane.d"
UNITS="$WORK/systemd"
mkdir -p "$FAKE" "$BASE" "$UNITS"

for tool in cat mkdir mv sed grep rm mktemp chmod dirname basename cmp; do
    ln -s "$(command -v "$tool")" "$BASE/$tool"
done

fake() { # name, body
    printf '#!%s\necho "%s $*" >> "%s"\n%s\n' "$BASH_BIN" "$1" "$CALLS" "$2" > "$FAKE/$1"
    chmod +x "$FAKE/$1"
}

# The stand-in bodies are single-quoted on purpose: they must expand when the stand-in runs.
# shellcheck disable=SC2016
install_fakes() {
    rm -rf "$FAKE"; mkdir -p "$FAKE"
    fake id 'echo "${FAKE_UID:-0}"'
    fake apt-get ''
    fake cupsctl ''
    fake lpadmin 'exit "${FAKE_LPADMIN_RC:-0}"'
    # Answers like the real lpstat: "device for NAME: URI", or an error when there is no such queue.
    fake lpstat 'if [ -n "${FAKE_QUEUE_URI:-}" ]; then for a in "$@"; do name="$a"; done; echo "device for $name: $FAKE_QUEUE_URI"; else echo "lpstat: Invalid destination name in list" >&2; exit 1; fi'
    fake systemctl 'case "$*" in "restart "*) exit "${FAKE_START_RC:-0}" ;; "is-active "*) echo "${FAKE_ACTIVE:-inactive}" ;; esac'
    fake getent 'if [ -n "${FAKE_NO_NAME:-}" ]; then exit 2; else echo "192.168.1.57 $2"; fi'
    fake curl 'if [ -n "${FAKE_STATUS:-}" ]; then echo "$FAKE_STATUS"; else exit 7; fi'
    # Answers like dpkg-query -W -f='${db:Status-Status}' ipp-usb.
    fake dpkg-query 'if [ -n "${FAKE_IPP_USB:-}" ]; then printf installed; else echo "dpkg-query: no packages found matching ipp-usb" >&2; exit 1; fi'
    fake scanimage "echo \"device \\\`airscan:e0:Brother DCP-T220' is a eSCL Brother DCP-T220 ip=192.168.1.57\""
}

SET=() # environment for the next run, as NAME=value
run() {
    rm -f "$CALLS"; : > "$CALLS"
    OUT="$(env -i PATH="$FAKE:$BASE" SANE_CONF_DIR="$SANE" SYSTEMD_DIR="$UNITS" "${SET[@]}" "$BASH_BIN" "$SCRIPT" "$@" 2>&1)"
    RC=$?
    SET=()
}

FAILED=0
CHECKS=0
check() { # description, command...
    CHECKS=$((CHECKS + 1))
    local what=$1; shift
    if ! "$@"; then
        FAILED=$((FAILED + 1))
        echo "FAIL: $what"
        echo "      exit code: $RC"
        echo "      output:    ${OUT//$'\n'/$'\n'                 }"
        echo "      calls:     $(tr_calls)"
    fi
}
tr_calls() { local line out=""; while IFS= read -r line; do out="${out}[$line] "; done < "$CALLS"; echo "${out:-none}"; }

exit_is() { [ "$RC" -eq "$1" ]; }
says() { case "$OUT" in *"$1"*) return 0 ;; *) return 1 ;; esac; }
called() { grep -q -x -F -- "$1" "$CALLS"; }
called_like() { grep -q -- "$1" "$CALLS"; }
not_called() { ! grep -q -- "^$1 " "$CALLS"; }

install_fakes

# --- usage -----------------------------------------------------------------

run
check "no command: exit code 2" exit_is 2
check "no command: prints usage" says "Usage:"
check "no command: lists every command" says "packages"
check "no command: touches nothing" not_called "apt-get"

run frobnicate
check "unknown command: exit code 2" exit_is 2
check "unknown command: names it" says "frobnicate"

# --- packages --------------------------------------------------------------

SET=(FAKE_UID=1000); run packages
check "packages without root: refuses" exit_is 1
check "packages without root: says to use sudo" says "sudo"
check "packages without root: installs nothing" not_called "apt-get"

run packages
check "packages: succeeds" exit_is 0
check "packages: installs exactly the planned list, and nothing the packages merely recommend" \
    called "apt-get install -y --no-install-recommends cups cups-filters avahi-daemon libnss-mdns sane-utils sane-airscan curl"
check "packages: says ipp-usb is not on this computer" says "ipp-usb is not installed"

SET=(FAKE_IPP_USB=1); run packages
check "packages, ipp-usb was already there: still succeeds" exit_is 0
check "packages, ipp-usb was already there: warns that it takes over the printer's USB" says "ipp-usb is installed"
check "packages, ipp-usb was already there: does not remove it" not_called "apt-get remove"
# Asking whether ipp-usb is installed (dpkg-query) is fine. Handing it to apt-get is not.
apt_never_given_ipp_usb() { ! grep -q "^apt-get .*ipp-usb" "$CALLS"; }
check "packages: never hands ipp-usb to apt-get" apt_never_given_ipp_usb

# --- printer ---------------------------------------------------------------

SET=(FAKE_UID=1000); run printer
check "printer without root: refuses" exit_is 1
check "printer without root: changes nothing" not_called "lpadmin"

run printer
check "printer, no queue yet: succeeds" exit_is 0
check "printer, no queue yet: turns on sharing" called "cupsctl --share-printers"
check "printer, no queue yet: creates the queue at the bridge with the generic driver" \
    called_like "^lpadmin -p DCP-T220-bridge -E -v ipp://printer-bridge.local:631/ipp/print -m everywhere -o printer-is-shared=true"

SET=(FAKE_QUEUE_URI=usb://Brother/DCP-T220?serial=E0); run printer
check "printer, name taken by another address: stops" exit_is 1
check "printer, name taken: shows the address it found" says "usb://Brother/DCP-T220?serial=E0"
check "printer, name taken: does not touch the queue" not_called "lpadmin"
check "printer, name taken: does not touch CUPS settings" not_called "cupsctl"

SET=(FAKE_QUEUE_URI=ipp://printer-bridge.local:631/ipp/print); run printer
check "printer, run a second time: succeeds" exit_is 0
check "printer, run a second time: leaves the queue alone" not_called "lpadmin"

SET=(BRIDGE_HOST=localhost BRIDGE_PORT=60000 QUEUE=DCP-T220-cable); run printer
check "printer, cable-check settings: uses them" \
    called_like "^lpadmin -p DCP-T220-cable -E -v ipp://localhost:60000/ipp/print -m everywhere "

SET=(FAKE_LPADMIN_RC=1); run printer
check "printer, the printer does not answer: fails" exit_is 1
check "printer, the printer does not answer: says what to check" says "switched on"

# --- scanner ---------------------------------------------------------------

rm -rf "$SANE"
SET=(FAKE_UID=1000); run scanner
check "scanner without root: refuses" exit_is 1
no_scan_file() { [ ! -e "$SANE/airscan.conf.d/DCP-T220-bridge.conf" ]; }
check "scanner without root: writes nothing" no_scan_file

run scanner
check "scanner, scanner software missing: stops" exit_is 1
check "scanner, scanner software missing: says how to get it" says "packages"

mkdir -p "$SANE"
run scanner
scan_file_has() { grep -q -x -F -- "$1" "$SANE/airscan.conf.d/DCP-T220-bridge.conf"; }
check "scanner: succeeds" exit_is 0
check "scanner: file has the devices section" scan_file_has "[devices]"
check "scanner: file points at the bridge" scan_file_has '"Brother DCP-T220 (DCP-T220-bridge)" = http://printer-bridge.local:631/eSCL, eSCL'
cp_first="$(cat "$SANE/airscan.conf.d/DCP-T220-bridge.conf")"
run scanner
same_as_first() { [ "$(cat "$SANE/airscan.conf.d/DCP-T220-bridge.conf")" = "$cp_first" ]; }
check "scanner, run a second time: succeeds" exit_is 0
check "scanner, run a second time: same file" same_as_first

SET=(BRIDGE_HOST=localhost BRIDGE_PORT=60000 QUEUE=DCP-T220-cable); run scanner
cable_file_ok() { grep -q -x -F -- '"Brother DCP-T220 (DCP-T220-cable)" = http://localhost:60000/eSCL, eSCL' "$SANE/airscan.conf.d/DCP-T220-cable.conf"; }
check "scanner, cable-check settings: separate file with those settings" cable_file_ok
check "scanner, cable-check settings: the bridge file is untouched" same_as_first

# --- replace-cable -----------------------------------------------------------

UNIT="$UNITS/printer-bridge-cable"
no_units() { [ ! -e "$UNIT.socket" ] && [ ! -e "$UNIT.service" ]; }

SET=(FAKE_UID=1000); run replace-cable
check "replace-cable without root: refuses" exit_is 1
check "replace-cable without root: writes nothing" no_units

SET=(FAKE_NO_NAME=1); run replace-cable
check "replace-cable, the bridge's name is unknown here: refuses" exit_is 1
check "replace-cable, the bridge's name is unknown here: writes nothing" no_units

SET=(BRIDGE_HOST=localhost); run replace-cable
check "replace-cable, pointing at itself: refuses" exit_is 1
check "replace-cable, pointing at itself: writes nothing" no_units

run replace-cable
check "replace-cable: succeeds" exit_is 0
check "replace-cable: listens where ipp-usb did, on this computer only" \
    grep -q -x -F "ListenStream=127.0.0.1:60000" "$UNIT.socket"
check "replace-cable: passes everything to the bridge" \
    grep -q "^ExecStart=.*systemd-socket-proxyd .*printer-bridge.local:631$" "$UNIT.service"
check "replace-cable: starts now" called "systemctl restart printer-bridge-cable.socket"
check "replace-cable: starts at every boot" called "systemctl enable printer-bridge-cable.socket"
check "replace-cable: leaves the print queues alone" not_called "lpadmin"

SET=(FAKE_START_RC=1); run replace-cable
check "replace-cable, the port is taken: fails" exit_is 1
check "replace-cable, the port is taken: says why" says "60000"

SET=(FAKE_ACTIVE=active); run check
check "check: says that the bridge stands in for the cable" says "stands in for the printer's USB cable"
rm -f "$UNIT.socket" "$UNIT.service"
run check
check "check, replace-cable never used: does not mention it" not_called "systemctl"

# --- settings are checked before anything runs -------------------------------

SET=(QUEUE=../../etc/x); run scanner
check "odd queue name: exit code 2" exit_is 2
SET=("QUEUE=has space"); run printer
check "queue name with a space: exit code 2" exit_is 2
check "queue name with a space: changes nothing" not_called "lpadmin"
SET=("BRIDGE_HOST=evil.example/x?"); run printer
check "odd host name: exit code 2" exit_is 2
SET=(BRIDGE_PORT=http); run printer
check "port that is not a number: exit code 2" exit_is 2

# --- check -----------------------------------------------------------------

SET=('FAKE_STATUS={"firmware":"1.0","wifi":{"connected":true},"printer":{"connected":true,"vid":"04f9","ipp_usb":true,"interfaces":[]}}' FAKE_QUEUE_URI=ipp://printer-bridge.local:631/ipp/print); run check
check "check: succeeds" exit_is 0
check "check: asks the bridge on port 80" called_like "^curl .*http://printer-bridge.local/status.json"
check "check: reports IPP over USB" says "IPP over USB: yes"
check "check: reports the queue" says "ipp://printer-bridge.local:631/ipp/print"
check "check: lists scanners" says "airscan:e0"
check "check: needs no root and changes nothing" not_called "lpadmin"

SET=('FAKE_STATUS={"firmware":"1.0","wifi":{"connected":true},"printer":{"connected":false}}'); run check
check "check, no printer on the bridge: says so" says "no printer"
check "check, no queue: says so" says "No print queue named DCP-T220-bridge"

SET=('FAKE_STATUS={"firmware":"1.0","wifi":{"connected":true},"printer":{"connected":true,"vid":"0781","ipp_usb":false,"interfaces":[{"ipp_usb":false}]}}'); run check
check "check, a device without IPP over USB: says so" says "IPP over USB: no"

run check
check "check, bridge does not answer: still succeeds" exit_is 0
check "check, bridge does not answer: says so" says "No answer"

SET=(BRIDGE_HOST=localhost BRIDGE_PORT=60000 QUEUE=DCP-T220-cable); run check
check "check, cable-check settings: does not look for a bridge" not_called "curl"
check "check, cable-check settings: explains why" says "cable"

SET=(FAKE_IPP_USB=1); run check
check "check: reports that ipp-usb is installed" says "ipp-usb is installed"
run check
check "check: reports that ipp-usb is not installed" says "ipp-usb is not installed"

rm -f "$FAKE/curl" "$FAKE/lpstat" "$FAKE/scanimage" "$FAKE/dpkg-query"
run check
check "check, tools missing: says it cannot tell about ipp-usb" says "cannot tell whether ipp-usb is installed"
check "check, tools missing: still succeeds" exit_is 0
check "check, tools missing: says curl is missing" says "curl is not installed"
check "check, tools missing: says lpstat is missing" says "lpstat is not installed"
check "check, tools missing: says scanimage is missing" says "scanimage is not installed"
install_fakes

# ---------------------------------------------------------------------------

echo "$CHECKS checks, $FAILED failed"
[ "$FAILED" -eq 0 ]
