# Project Setup Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A repository that builds a step-1 bridge firmware (joins Wi-Fi, detects the printer, reports what it supports), with a first-draft Orange Pi script, wiring and bring-up notes, and an automatic build check.

**Architecture:** The firmware is an ESP-IDF project. All logic that does not touch hardware (reading USB descriptors, rendering the status JSON) lives in one plain-C component with no ESP-IDF includes, so it is tested on a normal Linux machine. The hardware-facing code (Wi-Fi, USB host, HTTP server) is thin glue around that component.

**Tech Stack:** ESP-IDF v5.5.7, C11, target `esp32s3`, `espressif/mdns` component, CMake and CTest for host tests, Bash for the Orange Pi script, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-18-printer-bridge-design.md`

## Global Constraints

- ESP-IDF version is exactly `v5.5.7`. Default target is `esp32s3`. The firmware must also build for `esp32s2`.
- Bridge name is `printer-bridge` (mDNS `printer-bridge.local`).
- Status page, `/status.json` and `/log.txt` are on port `80`. Port `631` is reserved for the pass-through and is not opened in this plan.
- IPP over USB means interface class `7`, subclass `1`, protocol `4`, with one bulk-in and one bulk-out endpoint.
- The Wi-Fi name and password never enter git. They come from `firmware/sdkconfig.defaults.local`, which is git-ignored, as is `firmware/sdkconfig`.
- Flash layout has two firmware slots and fits 4 MB of flash.
- Serial console is on UART, not on the USB pins.
- No Brother software anywhere.
- The Orange Pi script targets Debian and Ubuntu family systems and uses `apt`. It never changes or removes a print queue that already exists, and it never installs `ipp-usb`.
- Nothing in this plan has been run on real hardware. Docs must say so.

## Review Focus

Conditions the spec implies that are most likely to bite, and where each is pinned:

1. A USB device sends a malformed, cut-short or oversized configuration descriptor. The parser must stop cleanly and flag it, never read past the buffer. Pinned by Task 1 tests, run under AddressSanitizer.
2. The printer's name contains quotes, backslashes, control characters or non-ASCII text. `/status.json` must stay valid JSON. Pinned by Task 1 and Task 2 tests.
3. The printer is switched off or unplugged while the bridge runs. Status must flip to "not connected" with no crash or restart. Hardware only: pinned as a manual check in `docs/bring-up.md` (Task 5).
4. Wi-Fi is missing at boot, the password is wrong, or the Wi-Fi name was never set. The bridge must keep retrying without a reboot loop, still detect the printer, and say what is wrong on the serial log. Hardware only: manual check in `docs/bring-up.md` (Task 5).
5. Something other than the printer is plugged in. Status must report it as found, with "IPP over USB: no". Pinned by a Task 1 test for the classification and a manual check in `docs/bring-up.md`.

---

## File Structure

```
.gitignore
README.md
.github/workflows/build.yml
docs/hardware.md
docs/bring-up.md
docs/images/printer-bridge-design.png   (+ .mmd source)
firmware/CMakeLists.txt
firmware/sdkconfig.defaults
firmware/sdkconfig.defaults.local.example
firmware/partitions.csv
firmware/components/bridge_core/         plain C, no ESP-IDF includes
    CMakeLists.txt
    include/usb_desc.h        usb_desc.c        descriptor parsing
    include/bridge_status.h   bridge_status.c   status record -> JSON
    include/ring_log.h        ring_log.c        fixed-size "last N bytes" text buffer
firmware/test_host/                      host tests for bridge_core
    CMakeLists.txt  check.h  test_usb_desc.c  test_bridge_status.c  test_ring_log.c
firmware/main/
    CMakeLists.txt  idf_component.yml  Kconfig.projbuild
    main.c            start-up order
    bridge_state.c/.h the one shared status record, behind a mutex
    wifi_sta.c/.h     join Wi-Fi, retry forever
    usb_printer.c/.h  USB host, detect and describe the device
    log_capture.c/.h  copies the firmware log into a ring_log
    status_server.c/.h HTTP server on port 80
    index.html        status page, embedded in the firmware
host/setup-orangepi.sh
host/README.md
```

---

### Task 1: USB descriptor parsing (`bridge_core`)

**Files:**
- Create: `firmware/components/bridge_core/include/usb_desc.h`, `firmware/components/bridge_core/usb_desc.c`, `firmware/components/bridge_core/CMakeLists.txt`
- Create: `firmware/test_host/CMakeLists.txt`, `firmware/test_host/check.h`, `firmware/test_host/test_usb_desc.c`
- Create: `.gitignore`

**Interfaces:**
- Produces (`usb_desc.h`):

```c
#define USB_DESC_MAX_INTERFACES 12   /* each alternate setting is one entry */
#define USB_DESC_MAX_ENDPOINTS  4

typedef struct {
    uint8_t  address;          /* bEndpointAddress, bit 7 set = IN */
    uint8_t  attributes;       /* bmAttributes, low 2 bits: 2 = bulk */
    uint16_t max_packet_size;  /* wMaxPacketSize, low 11 bits only */
} usb_desc_endpoint_t;

typedef struct {
    uint8_t number, alt_setting, class_code, subclass, protocol;
    uint8_t num_endpoints;     /* entries stored in endpoints[] */
    usb_desc_endpoint_t endpoints[USB_DESC_MAX_ENDPOINTS];
} usb_desc_interface_t;

typedef struct {
    uint8_t num_interfaces;    /* entries stored in interfaces[] */
    bool    truncated;         /* blob malformed or cut short, or more items than fit */
    usb_desc_interface_t interfaces[USB_DESC_MAX_INTERFACES];
} usb_desc_config_t;

/* false only when data is not a configuration descriptor at all
   (NULL, len < 9, or bDescriptorType != 2). Otherwise true, with
   everything that could be read and `truncated` set if anything was lost. */
bool usb_desc_parse_config(const uint8_t *data, size_t len, usb_desc_config_t *out);

/* class 7, subclass 1, protocol 4, with at least one bulk IN and one bulk OUT endpoint */
bool usb_desc_is_ipp_usb(const usb_desc_interface_t *intf);
int  usb_desc_count_ipp_usb(const usb_desc_config_t *cfg);

/* USB string descriptor (bLength, type 3, UTF-16LE) -> UTF-8.
   Always NUL-terminates when out_size > 0. Never splits a UTF-8 character.
   Unpaired surrogates become '?'. Returns bytes written, not counting the NUL. */
size_t usb_desc_string_to_utf8(const uint8_t *str_desc, size_t len, char *out, size_t out_size);
```

- [ ] **Step 1: Write `check.h` and the failing tests in `test_usb_desc.c`**

`check.h` gives `CHECK(cond)` (prints file, line and expression on failure, counts it) and `CHECK_DONE()` (returns non-zero from `main` if any failed). One test function per line below, each building its descriptor as a `static const uint8_t[]`:

| Test | Input | Asserts |
|---|---|---|
| `parses_printer_like_device` | 3 interfaces: `0` = 7/1/2 (bulk OUT `0x01`, bulk IN `0x82`), `1` = 255/255/255 (bulk IN `0x84`, bulk OUT `0x03`, interrupt IN `0x85`), `2` = 7/1/4 (bulk OUT `0x06`, bulk IN `0x87`), full-speed packet size 64 | returns true, `num_interfaces == 3`, `truncated == false`, every class/subclass/protocol/endpoint field, `count_ipp_usb == 1`, only entry 2 `is_ipp_usb` |
| `records_alternate_settings` | interface 0 alt 0 = 7/1/2, interface 0 alt 1 = 7/1/4 | 2 entries, entry 1 has `alt_setting == 1` and `is_ipp_usb` |
| `ipp_needs_both_bulk_directions` | 7/1/4 with only a bulk OUT; 7/1/4 with bulk OUT and interrupt IN | neither `is_ipp_usb` |
| `skips_unknown_descriptors` | class-specific (type `0x24`) and interface-association (type `0x0B`) descriptors between interfaces | interfaces still parsed, `truncated == false` |
| `masks_max_packet_size` | endpoint `wMaxPacketSize = 0x1400` | `max_packet_size == 0x400` |
| `rejects_non_config` | `NULL`; 8 bytes; first descriptor type 1 | returns false |
| `flags_short_buffer` | valid descriptor, `len` cut in the middle of interface 2's endpoint | returns true, `truncated == true`, interfaces 0 and 1 complete |
| `flags_total_length_beyond_buffer` | `wTotalLength` larger than `len` | true, `truncated == true` |
| `stops_on_zero_length_descriptor` | a descriptor with `bLength == 0` after interface 0 | true, `truncated == true`, returns (no hang) |
| `stops_on_undersized_interface` | interface descriptor with `bLength == 4` | true, `truncated == true` |
| `caps_interfaces` | 14 interfaces | `num_interfaces == 12`, `truncated == true` |
| `caps_endpoints` | one interface with 6 endpoints | `num_endpoints == 4`, `truncated == true` |
| `string_ascii` | "Brother" as a string descriptor | out `"Brother"`, returns 7 |
| `string_non_ascii` | U+00E9, U+0E01, and a surrogate pair U+1F5A8 | exact UTF-8 bytes |
| `string_unpaired_surrogate` | lone `0xD83D` | `"?"` |
| `string_small_buffer` | U+0E01 U+0E02 into `out_size == 5` | writes one 3-byte character, NUL-terminated, returns 3 |
| `string_malformed` | `NULL`; `len == 1`; `bLength` greater than `len`; wrong type; odd `bLength`; `out_size == 0` | returns 0, writes only a NUL when `out_size > 0`, no out-of-bounds read |

- [ ] **Step 2: Write `firmware/test_host/CMakeLists.txt` and run to see the tests fail**

Builds one executable per `test_*.c` from the test file plus `../components/bridge_core/*.c`, with `-std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all`, and registers each with `add_test`.

Run: `cmake -S firmware/test_host -B build/test_host && cmake --build build/test_host`
Expected: build FAILS (no `usb_desc.c` yet).

- [ ] **Step 3: Implement `usb_desc.c`**

Walk the blob by `bLength`. Never read a field without first checking that the whole descriptor lies inside `min(len, wTotalLength)`. Endpoint descriptors attach to the most recent interface entry. No ESP-IDF includes: only `<stdint.h>`, `<stdbool.h>`, `<stddef.h>`, `<string.h>`.

- [ ] **Step 4: Run the tests**

Run: `cmake --build build/test_host && ctest --test-dir build/test_host --output-on-failure`
Expected: `test_usb_desc` passes, no sanitizer reports.

- [ ] **Step 5: Add `bridge_core/CMakeLists.txt` and `.gitignore`, then commit**

`idf_component_register(SRCS "usb_desc.c" INCLUDE_DIRS "include")` (Task 2 adds its source). `.gitignore`: `build/`, `firmware/build/`, `firmware/sdkconfig`, `firmware/sdkconfig.old`, `firmware/sdkconfig.defaults.local`, `firmware/managed_components/`.

---

### Task 2: Status record to JSON (`bridge_core`)

**Files:**
- Create: `firmware/components/bridge_core/include/bridge_status.h`, `firmware/components/bridge_core/bridge_status.c`, `firmware/components/bridge_core/include/ring_log.h`, `firmware/components/bridge_core/ring_log.c`
- Modify: `firmware/components/bridge_core/CMakeLists.txt`
- Test: `firmware/test_host/test_bridge_status.c`, `firmware/test_host/test_ring_log.c`

**Interfaces:**
- Consumes: `usb_desc_config_t`, `usb_desc_is_ipp_usb`, `usb_desc_count_ipp_usb` from Task 1.
- Produces (`bridge_status.h`):

```c
typedef struct {
    char     firmware_version[32];
    uint32_t uptime_s;
    bool     wifi_connected;
    char     ip[16];
    int      rssi;                 /* dBm; meaningful only when wifi_connected */
    bool     printer_connected;
    uint16_t vid, pid;
    uint8_t  usb_speed;            /* 0 low, 1 full, 2 high */
    char     manufacturer[64], product[64], serial[64];   /* UTF-8 */
    usb_desc_config_t config;
    uint16_t raw_config_len;       /* bytes stored in raw_config */
    uint8_t  raw_config[512];      /* the configuration descriptor as received, cut at 512 */
} bridge_status_t;

/* Like snprintf: returns the length the full JSON needs (without the NUL),
   writes at most buf_size - 1 bytes plus a NUL. buf may be NULL when buf_size is 0. */
size_t bridge_status_to_json(const bridge_status_t *st, char *buf, size_t buf_size);
```

JSON shape (key order fixed, no whitespace):

```json
{"firmware":"1.0","uptime_s":12,
 "wifi":{"connected":true,"ip":"192.168.1.50","rssi":-58},
 "printer":{"connected":true,"vid":"04f9","pid":"0474","speed":"full",
   "manufacturer":"Brother","product":"DCP-T220","serial":"E1234",
   "ipp_usb":true,"ipp_usb_interfaces":1,"descriptor_truncated":false,
   "descriptor_hex":"0902...",
   "interfaces":[{"number":2,"alt":0,"class":7,"subclass":1,"protocol":4,"ipp_usb":true,
     "endpoints":[{"address":"06","direction":"out","type":"bulk","max_packet":64}]}]}}
```

When `printer_connected` is false the printer object is exactly `{"connected":false}`. When `wifi_connected` is false the wifi object is exactly `{"connected":false}`. `speed` is `"low"`, `"full"` or `"high"`. Endpoint `type` is `"control"`, `"isochronous"`, `"bulk"` or `"interrupt"`. `vid`, `pid` and endpoint `address` are lower-case hex strings, zero-padded. `descriptor_hex` is `raw_config` as lower-case hex with no separators.

Also produces (`ring_log.h`), a text buffer that keeps the most recent bytes:

```c
typedef struct { char *buf; size_t size, head, used; } ring_log_t;

void   ring_log_init(ring_log_t *r, char *storage, size_t size);
void   ring_log_write(ring_log_t *r, const char *data, size_t len);   /* oldest bytes are overwritten */
size_t ring_log_read(const ring_log_t *r, char *out, size_t out_size); /* oldest first; returns bytes copied; no NUL added */
```

`ring_log` does no locking; the caller serialises access.

- [ ] **Step 1: Write the failing tests in `test_bridge_status.c`**

| Test | Asserts |
|---|---|
| `nothing_connected` | output equals `{"firmware":"t","uptime_s":0,"wifi":{"connected":false},"printer":{"connected":false}}` exactly |
| `printer_and_wifi_connected` | built from Task 1's printer-like descriptor: output equals the full expected string, byte for byte |
| `escapes_strings` | product `He said "hi"\\ \n \x01 กข` gives `He said \"hi\"\\ \n \u0001 กข` inside the JSON (UTF-8 passed through, control characters as `\u00XX`) |
| `reports_needed_length` | with `buf_size == 0` and `buf == NULL` returns the same length as a full render; with `buf_size == 10` returns that length and writes 9 bytes plus NUL |
| `unterminated_fields_are_safe` | `product` filled with 64 non-NUL bytes: output is valid, contains at most 64 of them, no out-of-bounds read |
| `descriptor_hex_is_bounded` | `raw_config_len` set to 600 (beyond the array): at most 512 bytes are rendered |

And in `test_ring_log.c`:

| Test | Asserts |
|---|---|
| `empty_reads_nothing` | read returns 0 |
| `keeps_everything_that_fits` | write "abc", "def" into size 8: read gives "abcdef" |
| `overwrites_oldest` | write "abcdef", "ghij" into size 8: read gives "cdefghij" |
| `write_larger_than_buffer` | write 20 bytes into size 8: read gives the last 8 |
| `partial_read` | `out_size` 3 of 6 stored: returns the 3 oldest bytes |
| `zero_size_is_safe` | init with size 0, write and read do nothing and return 0 |

- [ ] **Step 2: Run to verify they fail**

Run: `cmake -S firmware/test_host -B build/test_host && cmake --build build/test_host`
Expected: build FAILS (no `bridge_status.c` or `ring_log.c`).

- [ ] **Step 3: Implement `bridge_status.c` and `ring_log.c`**

One small bounded writer (`buf`, `size`, running `needed` length) that every emit goes through, so truncation and the returned length come from a single place.

- [ ] **Step 4: Run the tests**

Run: `cmake --build build/test_host && ctest --test-dir build/test_host --output-on-failure`
Expected: all three test programs pass, no sanitizer reports.

- [ ] **Step 5: Commit**

---

### Task 3: Step-1 firmware

**Files:**
- Create: `firmware/CMakeLists.txt`, `firmware/sdkconfig.defaults`, `firmware/sdkconfig.defaults.local.example`, `firmware/partitions.csv`
- Create: `firmware/main/CMakeLists.txt`, `idf_component.yml`, `Kconfig.projbuild`, `main.c`, `bridge_state.c/.h`, `wifi_sta.c/.h`, `usb_printer.c/.h`, `log_capture.c/.h`, `status_server.c/.h`, `index.html`

**Interfaces:**
- Consumes: everything Tasks 1 and 2 produce.
- Produces (internal to `main/`):

```c
/* bridge_state.h : the only owner of the shared bridge_status_t */
void bridge_state_init(void);
void bridge_state_set_wifi(bool connected, const char *ip);          /* ip may be NULL */
void bridge_state_set_printer(const bridge_status_t *printer_fields); /* copies vid..config, sets printer_connected */
void bridge_state_clear_printer(void);
void bridge_state_snapshot(bridge_status_t *out);                    /* fills uptime_s and rssi at call time */

void   log_capture_start(void);                       /* log_capture.h: call first in app_main */
size_t log_capture_read(char *out, size_t out_size);  /* oldest first, no NUL added */

void wifi_sta_start(void);         /* wifi_sta.h */
void usb_printer_start(void);      /* usb_printer.h */
void status_server_start(void);    /* status_server.h */
```

Fixed values:

| Item | Value |
|---|---|
| Kconfig options | `BRIDGE_WIFI_SSID` (string, default empty), `BRIDGE_WIFI_PASSWORD` (string, default empty), `BRIDGE_HOSTNAME` (string, default `printer-bridge`) |
| `sdkconfig.defaults` | default target `esp32s3`, nothing else chip-specific; flash size 4 MB; custom partition table `partitions.csv`; console on UART with no secondary console |
| `partitions.csv` | `nvs` 0x9000 size 0x6000; `otadata` 0xf000 size 0x2000; `phy_init` 0x11000 size 0x1000; `ota_0` 0x20000 size 0x1E0000; `ota_1` 0x200000 size 0x1E0000 |
| Local settings | `firmware/CMakeLists.txt` adds `sdkconfig.defaults.local` to `SDKCONFIG_DEFAULTS` only when the file exists |
| mDNS | component `espressif/mdns` `^1.8.0`; hostname from `BRIDGE_HOSTNAME`; advertises `_http._tcp` on port 80 |
| Wi-Fi | station mode; power save off; DHCP hostname from `BRIDGE_HOSTNAME`; on disconnect retry after 1 s, doubling to a 30 s ceiling, forever; delay reset on getting an IP; retry is scheduled with a timer, never by sleeping in the event handler; empty `BRIDGE_WIFI_SSID` logs one clear error and does not start Wi-Fi |
| USB | host library task plus one client task; first device only, others are logged and ignored; on attach: open, read device descriptor, active configuration descriptor and the three strings, parse with Task 1, publish with `bridge_state_set_printer`, log a one-line summary including "IPP over USB: yes/no"; on removal: close and `bridge_state_clear_printer`; no interface is claimed in this step |
| Log capture | 8 KB `ring_log`; every log line still goes to the serial port and is also copied into the buffer, under a lock that is safe from any task |
| HTTP | port 80; `GET /` serves `index.html` (embedded); `GET /status.json` renders with Task 2 into a heap buffer sized from the returned length; `GET /log.txt` serves the captured log as `text/plain`; all with `Cache-Control: no-store` |
| `index.html` | one self-contained file, no external resources; polls `/status.json` every 3 s; shows Wi-Fi, printer identity, a plain "IPP over USB: yes/no" line and the interface table; links to `/status.json` and `/log.txt`; says so when the bridge stops answering |

- [ ] **Step 1: Write the project files and sources**

- [ ] **Step 2: Build**

Run (ESP-IDF v5.5.7 environment loaded): `idf.py -C firmware -B build/esp32s3 build`, then `idf.py -C firmware -B build/esp32s2 -DIDF_TARGET=esp32s2 -DSDKCONFIG=build/esp32s2/sdkconfig build`
Expected: both builds succeed with no warnings from this project's sources; each app binary is smaller than the 0x1E0000 slot.

Where the component registry is unreachable, build with `IDF_COMPONENT_MANAGER=0` and `-DEXTRA_COMPONENT_DIRS=<checkout of esp-protocols at tag mdns-v1.16.1>/components/mdns`.

- [ ] **Step 3: Re-run the host tests, then commit**

---

### Task 4: Orange Pi script, first draft

**Files:**
- Create: `host/setup-orangepi.sh`, `host/README.md`

**Interfaces:**
- Produces: `host/setup-orangepi.sh <command>` with commands `packages`, `printer`, `scanner`, `check`. Settings by environment variable: `BRIDGE_HOST` (default `printer-bridge.local`), `BRIDGE_PORT` (default `631`), `QUEUE` (default `DCP-T220-bridge`). Setting `BRIDGE_HOST=localhost BRIDGE_PORT=60000 QUEUE=DCP-T220-cable` points the same commands at a local `ipp-usb` for the cable check.

| Command | Does |
|---|---|
| `packages` | `apt-get install -y cups cups-filters avahi-daemon libnss-mdns sane-utils sane-airscan curl` |
| `printer` | turns on CUPS printer sharing; creates queue `$QUEUE` at `ipp://$BRIDGE_HOST:$BRIDGE_PORT/ipp/print` with driver `everywhere`, shared; if a queue of that name already exists with a different address, stops with a message and changes nothing |
| `scanner` | writes `/etc/sane.d/airscan.conf.d/$QUEUE.conf` with `"Brother DCP-T220 ($QUEUE)" = http://$BRIDGE_HOST:$BRIDGE_PORT/eSCL, eSCL` under `[devices]` |
| `check` | reads `http://$BRIDGE_HOST/status.json`; reports the queue with `lpstat`; lists scanners with `scanimage -L`; each part reports and continues if its tool is missing |

Rules: `set -euo pipefail`; safe to run twice; commands that change the system refuse to run unless root; unknown or missing command prints usage and exits 2. Against the bridge, `printer` and `scanner` only work once steps 2 and 3 exist; the README says so. The README also gives the cable check (design step 0) as manual steps: the warning that `ipp-usb` takes over the printer's USB connection, how to install it, the three commands with the `localhost` settings, a test print, a test scan, and how to undo it all.

- [ ] **Step 1: Write the script and README**
- [ ] **Step 2: Check it**

Run: `bash -n host/setup-orangepi.sh && shellcheck host/setup-orangepi.sh` (skip shellcheck if not installed) and `host/setup-orangepi.sh; echo $?`
Expected: no syntax or shellcheck findings; usage text and exit code 2.

- [ ] **Step 3: Commit**

---

### Task 5: Docs and build check

**Files:**
- Create: `README.md` (replace the one-line stub), `docs/hardware.md`, `docs/bring-up.md`, `docs/images/printer-bridge-design.png`, `docs/images/printer-bridge-design.mmd`, `.github/workflows/build.yml`

Content:

- `README.md`: what this is, the diagram, current state ("step 1 of 4, compiles, not yet run on hardware"), repository layout, links to the three docs.
- `docs/hardware.md`: parts list; the 5 V rule from the spec; wiring for (a) a two-port dev board such as ESP32-S3-DevKitC-1 with a USB-A socket on GPIO19 (D-), GPIO20 (D+), 5V and GND, and (b) boards with a powered USB host socket; which port to flash from; a request to confirm the exact board.
- `docs/bring-up.md`: install ESP-IDF v5.5.7; create `sdkconfig.defaults.local`; build and flash; what the serial log and status page should show; the Review Focus manual checks 3, 4 and 5 as a tick list; what to send back (`/status.json` and `/log.txt`).
- `build.yml`: on pull requests and pushes to `main`; job `host-tests` runs the CMake and CTest commands from Task 1; job `firmware` uses `espressif/esp-idf-ci-action@v1` with `esp_idf_version: v5.5.7` and `path: firmware`, once for `target: esp32s3` and once for `target: esp32s2`; job `shellcheck` checks `host/*.sh`.

- [ ] **Step 1: Write the files; render the diagram from the `.mmd` source**
- [ ] **Step 2: Verify every command and path in the docs against the repository, then commit**
