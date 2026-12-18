/* Host tests for bridge_status.c. Run under AddressSanitizer (see CMakeLists.txt). */
#include <stdlib.h>

#include "bridge_status.h"
#include "check.h"

#define CFG(total, nintf) 9, 2, (uint8_t)((total) & 0xFF), (uint8_t)((total) >> 8), (nintf), 1, 0, 0xC0, 0
#define INTF(num, alt, neps, cls, sub, proto) 9, 4, (num), (alt), (neps), (cls), (sub), (proto), 0
#define EP(addr, attr, mps) 7, 5, (addr), (attr), (uint8_t)((mps) & 0xFF), (uint8_t)((mps) >> 8), 0

/* Same shape as the printer-like device in test_usb_desc.c. */
static const uint8_t PRINTER_LIKE[] = {
    CFG(85, 3),
    INTF(0, 0, 2, 7, 1, 2), EP(0x01, 2, 64), EP(0x82, 2, 64),
    INTF(1, 0, 3, 255, 255, 255), EP(0x84, 2, 64), EP(0x03, 2, 64), EP(0x85, 3, 8),
    INTF(2, 0, 2, 7, 1, 4), EP(0x06, 2, 64), EP(0x87, 2, 64),
};

/*
 * A zeroed status on the heap, exactly sizeof(bridge_status_t) bytes, so that
 * AddressSanitizer reports any read past the end of the record.
 */
static bridge_status_t *new_status(void)
{
    bridge_status_t *st = calloc(1, sizeof(*st));
    strcpy(st->firmware_version, "t");
    return st;
}

/* Renders into a heap buffer sized exactly for the result. Caller frees. */
static char *render(const bridge_status_t *st)
{
    size_t needed = bridge_status_to_json(st, NULL, 0);
    char *buf = malloc(needed + 1);
    size_t again = bridge_status_to_json(st, buf, needed + 1);
    CHECK(again == needed);
    CHECK(strlen(buf) == needed);
    return buf;
}

static void fill_connected(bridge_status_t *st)
{
    strcpy(st->firmware_version, "1.0");
    st->uptime_s = 12;
    st->wifi_connected = true;
    strcpy(st->ip, "192.168.1.50");
    st->rssi = -58;
    st->printer_connected = true;
    st->vid = 0x04f9;
    st->pid = 0x0474;
    st->usb_speed = 1;
    strcpy(st->manufacturer, "Brother");
    strcpy(st->product, "DCP-T220");
    strcpy(st->serial, "E1234");
    CHECK(usb_desc_parse_config(PRINTER_LIKE, sizeof(PRINTER_LIKE), &st->config));
    static const uint8_t raw[] = {0x09, 0x02, 0xAB, 0x0F};
    memcpy(st->raw_config, raw, sizeof(raw));
    st->raw_config_len = sizeof(raw);
    st->num_configurations = 1;
    static const uint8_t raw_device[] = {0x12, 0x01, 0x00, 0x02};
    memcpy(st->raw_device, raw_device, sizeof(raw_device));
    st->raw_device_len = sizeof(raw_device);
}

static void nothing_connected(void)
{
    bridge_status_t *st = new_status();
    char *json = render(st);
    CHECK_STR(json, "{\"firmware\":\"t\",\"uptime_s\":0,"
                    "\"wifi\":{\"connected\":false},"
                    "\"printer\":{\"connected\":false}}");
    free(json);
    free(st);
}

static void disconnected_hides_stale_details(void)
{
    /* Details left over from an earlier connection must not be shown. */
    bridge_status_t *st = new_status();
    fill_connected(st);
    strcpy(st->firmware_version, "t");
    st->uptime_s = 0;
    st->wifi_connected = false;
    st->printer_connected = false;
    char *json = render(st);
    CHECK_STR(json, "{\"firmware\":\"t\",\"uptime_s\":0,"
                    "\"wifi\":{\"connected\":false},"
                    "\"printer\":{\"connected\":false}}");
    free(json);
    free(st);
}

static void printer_and_wifi_connected(void)
{
    bridge_status_t *st = new_status();
    fill_connected(st);
    char *json = render(st);
    CHECK_STR(json,
        "{\"firmware\":\"1.0\",\"uptime_s\":12,"
        "\"wifi\":{\"connected\":true,\"ip\":\"192.168.1.50\",\"rssi\":-58},"
        "\"printer\":{\"connected\":true,\"vid\":\"04f9\",\"pid\":\"0474\",\"speed\":\"full\","
        "\"manufacturer\":\"Brother\",\"product\":\"DCP-T220\",\"serial\":\"E1234\","
        "\"configurations\":1,"
        "\"ipp_usb\":true,\"ipp_usb_interfaces\":1,\"descriptor_truncated\":false,"
        "\"device_descriptor_hex\":\"12010002\","
        "\"descriptor_hex\":\"0902ab0f\","
        "\"interfaces\":["
        "{\"number\":0,\"alt\":0,\"class\":7,\"subclass\":1,\"protocol\":2,\"ipp_usb\":false,"
        "\"endpoints\":["
        "{\"address\":\"01\",\"direction\":\"out\",\"type\":\"bulk\",\"max_packet\":64},"
        "{\"address\":\"82\",\"direction\":\"in\",\"type\":\"bulk\",\"max_packet\":64}]},"
        "{\"number\":1,\"alt\":0,\"class\":255,\"subclass\":255,\"protocol\":255,\"ipp_usb\":false,"
        "\"endpoints\":["
        "{\"address\":\"84\",\"direction\":\"in\",\"type\":\"bulk\",\"max_packet\":64},"
        "{\"address\":\"03\",\"direction\":\"out\",\"type\":\"bulk\",\"max_packet\":64},"
        "{\"address\":\"85\",\"direction\":\"in\",\"type\":\"interrupt\",\"max_packet\":8}]},"
        "{\"number\":2,\"alt\":0,\"class\":7,\"subclass\":1,\"protocol\":4,\"ipp_usb\":true,"
        "\"endpoints\":["
        "{\"address\":\"06\",\"direction\":\"out\",\"type\":\"bulk\",\"max_packet\":64},"
        "{\"address\":\"87\",\"direction\":\"in\",\"type\":\"bulk\",\"max_packet\":64}]}"
        "]}}");
    free(json);
    free(st);
}

static void names_speeds_and_endpoint_types(void)
{
    bridge_status_t *st = new_status();
    st->printer_connected = true;
    st->usb_speed = 0;
    st->config.num_interfaces = 1;
    st->config.truncated = true;
    st->config.interfaces[0].num_endpoints = 2;
    st->config.interfaces[0].endpoints[0].attributes = 0; /* control */
    st->config.interfaces[0].endpoints[1].attributes = 1; /* isochronous */
    char *json = render(st);
    CHECK(strstr(json, "\"speed\":\"low\"") != NULL);
    CHECK(strstr(json, "\"type\":\"control\"") != NULL);
    CHECK(strstr(json, "\"type\":\"isochronous\"") != NULL);
    CHECK(strstr(json, "\"descriptor_truncated\":true") != NULL);
    CHECK(strstr(json, "\"ipp_usb\":false,\"ipp_usb_interfaces\":0") != NULL);
    CHECK(strstr(json, "\"descriptor_hex\":\"\"") != NULL);
    free(json);

    st->usb_speed = 2;
    json = render(st);
    CHECK(strstr(json, "\"speed\":\"high\"") != NULL);
    free(json);

    st->usb_speed = 9; /* not a speed the stack reports */
    json = render(st);
    CHECK(strstr(json, "\"speed\":\"unknown\"") != NULL);
    free(json);
    free(st);
}

static void escapes_strings(void)
{
    bridge_status_t *st = new_status();
    st->printer_connected = true;
    st->usb_speed = 1;
    /* He said "hi"\ <newline> <0x01> <tab> <CR> then two Thai letters */
    strcpy(st->product, "He said \"hi\"\\ \n \x01 \t \r \xE0\xB8\x81\xE0\xB8\x82");
    char *json = render(st);
    CHECK(strstr(json, "\"product\":\"He said \\\"hi\\\"\\\\ \\n \\u0001 \\t \\r "
                       "\xE0\xB8\x81\xE0\xB8\x82\",") != NULL);
    /* No raw control character survives anywhere in the output. */
    for (const char *p = json; *p; p++) {
        CHECK((unsigned char)*p >= 0x20);
    }
    free(json);
    free(st);
}

static void reports_needed_length(void)
{
    bridge_status_t *st = new_status();
    fill_connected(st);
    char *full = render(st);
    size_t needed = strlen(full);

    CHECK(bridge_status_to_json(st, NULL, 0) == needed);

    char small[12];
    memset(small, 'x', sizeof(small));
    CHECK(bridge_status_to_json(st, small, 10) == needed);
    CHECK(strlen(small) == 9);
    CHECK(memcmp(small, full, 9) == 0);
    CHECK(small[10] == 'x');

    char one[2] = {'x', 'x'};
    CHECK(bridge_status_to_json(st, one, 1) == needed);
    CHECK(one[0] == '\0');
    CHECK(one[1] == 'x');

    free(full);
    free(st);
}

static void unterminated_fields_are_safe(void)
{
    bridge_status_t *st = new_status();
    st->printer_connected = true;
    memset(st->firmware_version, 'F', sizeof(st->firmware_version));
    memset(st->manufacturer, 'M', sizeof(st->manufacturer));
    memset(st->product, 'P', sizeof(st->product));
    memset(st->serial, 'S', sizeof(st->serial));
    st->wifi_connected = true;
    memset(st->ip, '9', sizeof(st->ip));
    char *json = render(st);

    size_t f = 0, m = 0, p = 0, s = 0, nines = 0;
    for (const char *c = json; *c; c++) {
        f += (*c == 'F');
        m += (*c == 'M');
        p += (*c == 'P');
        s += (*c == 'S');
        nines += (*c == '9');
    }
    CHECK(f == 32);
    CHECK(m == 64);
    CHECK(p == 64);
    CHECK(s == 64);
    CHECK(nines == 16);
    CHECK(json[strlen(json) - 1] == '}');
    free(json);
    free(st);
}

static size_t hex_field_length(const char *json, const char *key)
{
    const char *start = strstr(json, key);
    if (start == NULL) {
        return (size_t)-1;
    }
    start += strlen(key);
    const char *end = strchr(start, '"');
    return end ? (size_t)(end - start) : (size_t)-1;
}

static void descriptor_hex_is_bounded(void)
{
    bridge_status_t *st = new_status();
    st->printer_connected = true;
    memset(st->raw_config, 0xAB, sizeof(st->raw_config));
    st->raw_config_len = 600; /* larger than the array */
    char *json = render(st);
    CHECK(hex_field_length(json, "\"descriptor_hex\":\"") == 2 * BRIDGE_STATUS_RAW_CONFIG_MAX);
    free(json);

    st->raw_config_len = 3;
    json = render(st);
    CHECK(strstr(json, "\"descriptor_hex\":\"ababab\"") != NULL);
    free(json);
    free(st);
}

static void reports_how_many_configurations_the_device_has(void)
{
    /*
     * The bridge reads only the active configuration. A device with more than
     * one may offer IPP over USB in another, so the count must be visible.
     */
    bridge_status_t *st = new_status();
    st->printer_connected = true;
    st->num_configurations = 2;
    char *json = render(st);
    CHECK(strstr(json, "\"configurations\":2,") != NULL);
    free(json);
    free(st);
}

static void device_descriptor_hex_is_bounded(void)
{
    bridge_status_t *st = new_status();
    st->printer_connected = true;
    memset(st->raw_device, 0xCD, sizeof(st->raw_device));
    st->raw_device_len = 200; /* larger than the array */
    char *json = render(st);
    CHECK(hex_field_length(json, "\"device_descriptor_hex\":\"") == 2 * BRIDGE_STATUS_RAW_DEVICE_MAX);
    free(json);

    st->raw_device_len = 2;
    json = render(st);
    CHECK(strstr(json, "\"device_descriptor_hex\":\"cdcd\",") != NULL);
    free(json);

    st->raw_device_len = 0;
    json = render(st);
    CHECK(strstr(json, "\"device_descriptor_hex\":\"\",") != NULL);
    free(json);
    free(st);
}

static size_t count_substr(const char *haystack, const char *needle)
{
    size_t n = 0;
    for (const char *p = strstr(haystack, needle); p; p = strstr(p + 1, needle)) {
        n++;
    }
    return n;
}

static void interface_counts_are_bounded(void)
{
    /* Counts that exceed the tables (a corrupted record) must not be followed. */
    bridge_status_t *st = new_status();
    st->printer_connected = true;
    st->config.num_interfaces = 200;
    for (int i = 0; i < USB_DESC_MAX_INTERFACES; i++) {
        st->config.interfaces[i].num_endpoints = 200;
    }
    char *json = render(st);
    CHECK(count_substr(json, "\"number\":") == USB_DESC_MAX_INTERFACES);
    CHECK(count_substr(json, "\"address\":") == USB_DESC_MAX_INTERFACES * USB_DESC_MAX_ENDPOINTS);
    free(json);
    free(st);
}

int main(void)
{
    nothing_connected();
    disconnected_hides_stale_details();
    printer_and_wifi_connected();
    names_speeds_and_endpoint_types();
    escapes_strings();
    reports_needed_length();
    unterminated_fields_are_safe();
    descriptor_hex_is_bounded();
    reports_how_many_configurations_the_device_has();
    device_descriptor_hex_is_bounded();
    interface_counts_are_bounded();
    CHECK_DONE();
}
