#!/usr/bin/env bash
# Updates the bridge's firmware over Wi-Fi. See docs/bring-up.md, "Updating over Wi-Fi".
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
private_key=$here/update_private_key.pem
public_key=$here/update_public_key.txt
host=${BRIDGE_HOST:-printer-bridge.local}
trial_seconds=240

usage() {
    cat <<EOF
Usage: firmware/update.sh key          make the update key (once, before the last flash by cable)
       firmware/update.sh send [FILE]  send the firmware (default: firmware/build/printer_bridge.bin)

BRIDGE_HOST=... sends to another address than printer-bridge.local.
EOF
}

fail() {
    echo "$*" >&2
    exit 1
}

to_hex() {
    od -An -v -tx1 | tr -d ' \n'
}

make_key() {
    [ ! -e "$private_key" ] || fail "There is a key already: $private_key"
    (umask 077 && openssl ecparam -name prime256v1 -genkey -noout -out "$private_key")
    openssl ec -in "$private_key" -pubout -outform DER 2>/dev/null | to_hex >"$public_key"
    echo >>"$public_key"
    touch "$here/main/CMakeLists.txt" # makes the next build notice the key
    echo "Made the update key. Now build and flash once by cable."
    echo "Keep $private_key to yourself. Without it, updates need the cable again."
}

# Reads one value from the bridge's one-line JSON answer.
field() {
    sed -n "s/.*\"$1\":\"\{0,1\}\([a-z0-9]*\).*/\1/p" <<<"$2"
}

ask_bridge() {
    curl -sS -f -m 10 "http://$host/update"
}

wait_for_verdict() {
    local expected=$1 end=$((SECONDS + trial_seconds)) state
    sleep 3
    while [ "$SECONDS" -lt "$end" ]; do
        if state=$(ask_bridge 2>/dev/null); then
            if [ "$(field running "$state")" != "$expected" ]; then
                fail "The new firmware did not work. The bridge went back to the one before."
            fi
            if [ "$(field trial "$state")" = false ]; then
                echo "Done. The bridge runs the new firmware."
                return
            fi
        fi
        sleep 2
    done
    fail "The bridge has not come back. Look at its power and its light, then try http://$host/"
}

send() {
    local file=$1 state nonce sha256 signature image answer code
    [ -f "$file" ] || fail "There is no $file. Build first: idf.py -C firmware build"
    [ -f "$private_key" ] || fail "There is no update key. Make one first: firmware/update.sh key"
    state=$(ask_bridge) || fail "The bridge at $host does not offer updates (see the line above)."
    nonce=$(field nonce "$state")
    image=$(tail -c 32 "$file" | to_hex) # the build's own checksum, which the bridge reports back
    if [ "$(field running "$state")" = "$image" ]; then
        echo "The bridge runs this firmware already."
        return
    fi
    sha256=$(openssl dgst -sha256 -r "$file" | cut -d' ' -f1)
    signature=$(printf 'printer-bridge-update\n%s\n%s\n' "$nonce" "$sha256" |
        openssl dgst -sha256 -sign "$private_key" | to_hex)

    echo "Sending $(($(wc -c <"$file") / 1024)) KB to $host ..."
    answer=$(curl -sS -m 180 -w '\n%{http_code}' -H 'Expect:' \
        -H 'Content-Type: application/octet-stream' \
        -H "X-Update-SHA256: $sha256" -H "X-Update-Signature: $signature" \
        --data-binary "@$file" "http://$host/update") || fail "Sending failed. The bridge keeps its firmware."
    code=${answer##*$'\n'}
    [ "$code" = 200 ] || fail "The bridge refused: ${answer%$'\n'*}"
    echo "Received. Waiting for the bridge to restart and prove that it works ..."
    wait_for_verdict "$image"
}

case ${1:-} in
key) make_key ;;
send) send "${2:-$here/build/printer_bridge.bin}" ;;
*)
    usage
    exit 1
    ;;
esac
