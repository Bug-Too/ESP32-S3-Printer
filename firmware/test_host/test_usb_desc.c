/* Host tests for usb_desc.c. Run under AddressSanitizer (see CMakeLists.txt). */
#include <stdlib.h>

#include "check.h"
#include "usb_desc.h"

/* Descriptor builders. Sizes: CFG 9, INTF 9, EP 7. */
#define CFG(total, nintf) 9, 2, (uint8_t)((total) & 0xFF), (uint8_t)((total) >> 8), (nintf), 1, 0, 0xC0, 0
#define INTF(num, alt, neps, cls, sub, proto) 9, 4, (num), (alt), (neps), (cls), (sub), (proto), 0
#define EP(addr, attr, mps) 7, 5, (addr), (attr), (uint8_t)((mps) & 0xFF), (uint8_t)((mps) >> 8), 0

#define BULK 2
#define INTR 3

/*
 * Parses from a heap copy that is exactly `len` bytes long, so that
 * AddressSanitizer reports any read past the end of the buffer.
 */
static bool parse_exact(const uint8_t *data, size_t len, usb_desc_config_t *out)
{
    uint8_t *copy = malloc(len ? len : 1);
    memcpy(copy, data, len);
    bool ok = usb_desc_parse_config(copy, len, out);
    free(copy);
    return ok;
}

/* Same idea for string descriptors. */
static size_t string_exact(const uint8_t *data, size_t len, char *out, size_t out_size)
{
    uint8_t *copy = malloc(len ? len : 1);
    memcpy(copy, data, len);
    size_t n = usb_desc_string_to_utf8(copy, len, out, out_size);
    free(copy);
    return n;
}

/* Shaped like a printer with a scanner: printer, vendor scanner, IPP-over-USB. */
static const uint8_t PRINTER_LIKE[] = {
    CFG(85, 3),
    INTF(0, 0, 2, 7, 1, 2), EP(0x01, BULK, 64), EP(0x82, BULK, 64),
    INTF(1, 0, 3, 255, 255, 255), EP(0x84, BULK, 64), EP(0x03, BULK, 64), EP(0x85, INTR, 8),
    INTF(2, 0, 2, 7, 1, 4), EP(0x06, BULK, 64), EP(0x87, BULK, 64),
};

static void parses_printer_like_device(void)
{
    usb_desc_config_t cfg;
    CHECK(sizeof(PRINTER_LIKE) == 85);
    CHECK(parse_exact(PRINTER_LIKE, sizeof(PRINTER_LIKE), &cfg));
    CHECK(cfg.num_interfaces == 3);
    CHECK(cfg.truncated == false);

    const usb_desc_interface_t *i0 = &cfg.interfaces[0];
    CHECK(i0->number == 0 && i0->alt_setting == 0);
    CHECK(i0->class_code == 7 && i0->subclass == 1 && i0->protocol == 2);
    CHECK(i0->num_endpoints == 2);
    CHECK(i0->endpoints[0].address == 0x01 && i0->endpoints[0].attributes == BULK);
    CHECK(i0->endpoints[0].max_packet_size == 64);
    CHECK(i0->endpoints[1].address == 0x82 && i0->endpoints[1].attributes == BULK);
    CHECK(i0->endpoints[1].max_packet_size == 64);

    const usb_desc_interface_t *i1 = &cfg.interfaces[1];
    CHECK(i1->number == 1 && i1->alt_setting == 0);
    CHECK(i1->class_code == 255 && i1->subclass == 255 && i1->protocol == 255);
    CHECK(i1->num_endpoints == 3);
    CHECK(i1->endpoints[0].address == 0x84 && i1->endpoints[0].attributes == BULK);
    CHECK(i1->endpoints[1].address == 0x03 && i1->endpoints[1].attributes == BULK);
    CHECK(i1->endpoints[2].address == 0x85 && i1->endpoints[2].attributes == INTR);
    CHECK(i1->endpoints[2].max_packet_size == 8);

    const usb_desc_interface_t *i2 = &cfg.interfaces[2];
    CHECK(i2->number == 2 && i2->alt_setting == 0);
    CHECK(i2->class_code == 7 && i2->subclass == 1 && i2->protocol == 4);
    CHECK(i2->num_endpoints == 2);
    CHECK(i2->endpoints[0].address == 0x06 && i2->endpoints[0].attributes == BULK);
    CHECK(i2->endpoints[1].address == 0x87 && i2->endpoints[1].attributes == BULK);

    CHECK(usb_desc_count_ipp_usb(&cfg) == 1);
    CHECK(!usb_desc_is_ipp_usb(i0));
    CHECK(!usb_desc_is_ipp_usb(i1));
    CHECK(usb_desc_is_ipp_usb(i2));
}

static void records_alternate_settings(void)
{
    static const uint8_t d[] = {
        CFG(55, 1),
        INTF(0, 0, 2, 7, 1, 2), EP(0x01, BULK, 64), EP(0x82, BULK, 64),
        INTF(0, 1, 2, 7, 1, 4), EP(0x01, BULK, 64), EP(0x82, BULK, 64),
    };
    usb_desc_config_t cfg;
    CHECK(sizeof(d) == 55);
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.num_interfaces == 2);
    CHECK(cfg.truncated == false);
    CHECK(cfg.interfaces[0].number == 0 && cfg.interfaces[0].alt_setting == 0);
    CHECK(!usb_desc_is_ipp_usb(&cfg.interfaces[0]));
    CHECK(cfg.interfaces[1].number == 0 && cfg.interfaces[1].alt_setting == 1);
    CHECK(usb_desc_is_ipp_usb(&cfg.interfaces[1]));
    CHECK(usb_desc_count_ipp_usb(&cfg) == 1);
}

static void ipp_needs_both_bulk_directions(void)
{
    static const uint8_t d[] = {
        CFG(48, 2),
        INTF(0, 0, 1, 7, 1, 4), EP(0x01, BULK, 64),
        INTF(1, 0, 2, 7, 1, 4), EP(0x02, BULK, 64), EP(0x83, INTR, 8),
    };
    usb_desc_config_t cfg;
    CHECK(sizeof(d) == 48);
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.num_interfaces == 2);
    CHECK(!usb_desc_is_ipp_usb(&cfg.interfaces[0]));
    CHECK(!usb_desc_is_ipp_usb(&cfg.interfaces[1]));
    CHECK(usb_desc_count_ipp_usb(&cfg) == 0);
}

/* A device that is not a printer at all (shaped like a USB memory stick). */
static void other_devices_are_not_ipp_usb(void)
{
    static const uint8_t d[] = {
        CFG(32, 1),
        INTF(0, 0, 2, 8, 6, 0x50), EP(0x81, BULK, 64), EP(0x02, BULK, 64),
    };
    usb_desc_config_t cfg;
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.num_interfaces == 1);
    CHECK(cfg.truncated == false);
    CHECK(usb_desc_count_ipp_usb(&cfg) == 0);
}

static void skips_unknown_descriptors(void)
{
    static const uint8_t d[] = {
        CFG(68, 2),
        8, 0x0B, 0, 2, 7, 1, 2, 0,             /* interface association */
        INTF(0, 0, 2, 7, 1, 2),
        5, 0x24, 0x00, 0x10, 0x01,             /* class-specific */
        EP(0x01, BULK, 64), EP(0x82, BULK, 64),
        INTF(1, 0, 2, 7, 1, 4), EP(0x03, BULK, 64), EP(0x84, BULK, 64),
    };
    usb_desc_config_t cfg;
    CHECK(sizeof(d) == 68);
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.truncated == false);
    CHECK(cfg.num_interfaces == 2);
    CHECK(cfg.interfaces[0].num_endpoints == 2);
    CHECK(cfg.interfaces[0].endpoints[1].address == 0x82);
    CHECK(cfg.interfaces[1].num_endpoints == 2);
    CHECK(usb_desc_count_ipp_usb(&cfg) == 1);
}

static void masks_max_packet_size(void)
{
    static const uint8_t d[] = {
        CFG(25, 1),
        INTF(0, 0, 1, 255, 0, 0), EP(0x81, BULK, 0x1400),
    };
    usb_desc_config_t cfg;
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.interfaces[0].num_endpoints == 1);
    CHECK(cfg.interfaces[0].endpoints[0].max_packet_size == 0x400);
}

static void rejects_non_config(void)
{
    usb_desc_config_t cfg;
    static const uint8_t eight[] = {9, 2, 9, 0, 0, 1, 0, 0xC0};
    static const uint8_t device[] = {18, 1, 0, 2, 0, 0, 0, 64, 0xF9, 0x04, 0x74, 0x04, 0, 1, 1, 2, 3, 1};
    CHECK(!usb_desc_parse_config(NULL, 85, &cfg));
    CHECK(!parse_exact(eight, sizeof(eight), &cfg));
    CHECK(!parse_exact(device, sizeof(device), &cfg));
    CHECK(!parse_exact(PRINTER_LIKE, 0, &cfg));
}

static void flags_short_buffer(void)
{
    /* Interface 2 starts at offset 62; its first endpoint covers 71..77. */
    usb_desc_config_t cfg;
    CHECK(parse_exact(PRINTER_LIKE, 74, &cfg));
    CHECK(cfg.truncated == true);
    CHECK(cfg.num_interfaces == 3);
    CHECK(cfg.interfaces[0].num_endpoints == 2);
    CHECK(cfg.interfaces[1].num_endpoints == 3);
    CHECK(cfg.interfaces[1].endpoints[2].address == 0x85);
    CHECK(cfg.interfaces[2].num_endpoints == 0);
    CHECK(usb_desc_count_ipp_usb(&cfg) == 0);
}

static void flags_short_buffer_at_every_length(void)
{
    /* Whatever the cut point, parsing is safe and reports the loss. */
    for (size_t len = 9; len < sizeof(PRINTER_LIKE); len++) {
        usb_desc_config_t cfg;
        CHECK(parse_exact(PRINTER_LIKE, len, &cfg));
        CHECK(cfg.truncated == true);
        CHECK(cfg.num_interfaces <= 3);
    }
}

static void flags_total_length_beyond_buffer(void)
{
    static const uint8_t d[] = {
        CFG(200, 1),
        INTF(0, 0, 2, 7, 1, 4), EP(0x01, BULK, 64), EP(0x82, BULK, 64),
    };
    usb_desc_config_t cfg;
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.truncated == true);
    CHECK(cfg.num_interfaces == 1);
    CHECK(cfg.interfaces[0].num_endpoints == 2);
}

static void ignores_bytes_after_total_length(void)
{
    /* wTotalLength covers interface 0 only; the bytes after it are not descriptors. */
    static const uint8_t d[] = {
        CFG(32, 1),
        INTF(0, 0, 2, 7, 1, 4), EP(0x01, BULK, 64), EP(0x82, BULK, 64),
        INTF(1, 0, 0, 7, 1, 4),
    };
    usb_desc_config_t cfg;
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.truncated == false);
    CHECK(cfg.num_interfaces == 1);
}

static void stops_on_zero_length_descriptor(void)
{
    static const uint8_t d[] = {
        CFG(50, 2),
        INTF(0, 0, 2, 7, 1, 2), EP(0x01, BULK, 64), EP(0x82, BULK, 64),
        0, 5, 0, 0, 0, 0, 0, 0, 0,
        INTF(1, 0, 0, 7, 1, 4),
    };
    usb_desc_config_t cfg;
    CHECK(sizeof(d) == 50);
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.truncated == true);
    CHECK(cfg.num_interfaces == 1);
}

static void stops_on_undersized_interface(void)
{
    static const uint8_t d[] = {
        CFG(22, 1),
        4, 4, 0, 0,
        INTF(1, 0, 0, 7, 1, 4),
    };
    usb_desc_config_t cfg;
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.truncated == true);
    CHECK(cfg.num_interfaces == 0);
}

static void stops_on_undersized_endpoint(void)
{
    static const uint8_t d[] = {
        CFG(27, 1),
        INTF(0, 0, 1, 7, 1, 4),
        2, 5,
        EP(0x82, BULK, 64),
    };
    usb_desc_config_t cfg;
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.truncated == true);
    CHECK(cfg.num_interfaces == 1);
    CHECK(cfg.interfaces[0].num_endpoints == 0);
}

static void flags_endpoint_before_any_interface(void)
{
    static const uint8_t d[] = {
        CFG(25, 1),
        EP(0x81, BULK, 64),
        INTF(0, 0, 0, 7, 1, 2),
    };
    usb_desc_config_t cfg;
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.truncated == true);
    CHECK(cfg.num_interfaces == 1);
    CHECK(cfg.interfaces[0].num_endpoints == 0);
}

static void caps_interfaces(void)
{
    /* 14 interfaces; the 13th has an endpoint that must not land on the 12th. */
    static const uint8_t d[] = {
        CFG(142, 14),
        INTF(0, 0, 0, 255, 0, 0),  INTF(1, 0, 0, 255, 0, 0),  INTF(2, 0, 0, 255, 0, 0),
        INTF(3, 0, 0, 255, 0, 0),  INTF(4, 0, 0, 255, 0, 0),  INTF(5, 0, 0, 255, 0, 0),
        INTF(6, 0, 0, 255, 0, 0),  INTF(7, 0, 0, 255, 0, 0),  INTF(8, 0, 0, 255, 0, 0),
        INTF(9, 0, 0, 255, 0, 0),  INTF(10, 0, 0, 255, 0, 0), INTF(11, 0, 0, 255, 0, 0),
        INTF(12, 0, 1, 255, 0, 0), EP(0x81, BULK, 64),
        INTF(13, 0, 0, 255, 0, 0),
    };
    usb_desc_config_t cfg;
    CHECK(sizeof(d) == 142);
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.num_interfaces == 12);
    CHECK(cfg.truncated == true);
    CHECK(cfg.interfaces[11].number == 11);
    CHECK(cfg.interfaces[11].num_endpoints == 0);
}

static void caps_endpoints(void)
{
    static const uint8_t d[] = {
        CFG(60, 1),
        INTF(0, 0, 6, 255, 0, 0),
        EP(0x81, BULK, 64), EP(0x02, BULK, 64), EP(0x83, BULK, 64),
        EP(0x04, BULK, 64), EP(0x85, BULK, 64), EP(0x06, BULK, 64),
    };
    usb_desc_config_t cfg;
    CHECK(sizeof(d) == 60);
    CHECK(parse_exact(d, sizeof(d), &cfg));
    CHECK(cfg.num_interfaces == 1);
    CHECK(cfg.interfaces[0].num_endpoints == 4);
    CHECK(cfg.interfaces[0].endpoints[3].address == 0x04);
    CHECK(cfg.truncated == true);
}

static void string_ascii(void)
{
    static const uint8_t d[] = {16, 3, 'B', 0, 'r', 0, 'o', 0, 't', 0, 'h', 0, 'e', 0, 'r', 0};
    char out[32];
    memset(out, 'x', sizeof(out));
    CHECK(string_exact(d, sizeof(d), out, sizeof(out)) == 7);
    CHECK_STR(out, "Brother");
}

static void string_non_ascii(void)
{
    /* U+00E9, U+0E01, U+1F5A8 (as the surrogate pair D83D DDA8) */
    static const uint8_t d[] = {10, 3, 0xE9, 0x00, 0x01, 0x0E, 0x3D, 0xD8, 0xA8, 0xDD};
    char out[32];
    CHECK(string_exact(d, sizeof(d), out, sizeof(out)) == 9);
    CHECK_STR(out, "\xC3\xA9\xE0\xB8\x81\xF0\x9F\x96\xA8");
}

static void string_unpaired_surrogate(void)
{
    static const uint8_t lone_high[] = {4, 3, 0x3D, 0xD8};
    static const uint8_t lone_low[] = {4, 3, 0x00, 0xDC};
    static const uint8_t high_then_letter[] = {6, 3, 0x3D, 0xD8, 'A', 0};
    char out[8];
    CHECK(string_exact(lone_high, sizeof(lone_high), out, sizeof(out)) == 1);
    CHECK_STR(out, "?");
    CHECK(string_exact(lone_low, sizeof(lone_low), out, sizeof(out)) == 1);
    CHECK_STR(out, "?");
    CHECK(string_exact(high_then_letter, sizeof(high_then_letter), out, sizeof(out)) == 2);
    CHECK_STR(out, "?A");
}

static void string_small_buffer(void)
{
    /* U+0E01 U+0E02: three UTF-8 bytes each. Only one fits in 5 bytes with the NUL. */
    static const uint8_t d[] = {6, 3, 0x01, 0x0E, 0x02, 0x0E};
    char out[8];
    memset(out, 'x', sizeof(out));
    CHECK(string_exact(d, sizeof(d), out, 5) == 3);
    CHECK(memcmp(out, "\xE0\xB8\x81\0", 4) == 0);
    CHECK(out[4] == 'x');

    memset(out, 'x', sizeof(out));
    CHECK(string_exact(d, sizeof(d), out, 1) == 0);
    CHECK(out[0] == '\0');
    CHECK(out[1] == 'x');
}

static void string_stops_at_embedded_nul(void)
{
    /* Some devices pad their strings with zero characters. */
    static const uint8_t d[] = {8, 3, 'A', 0, 0, 0, 'B', 0};
    char out[8];
    CHECK(string_exact(d, sizeof(d), out, sizeof(out)) == 1);
    CHECK_STR(out, "A");
}

static void string_malformed(void)
{
    static const uint8_t ok[] = {4, 3, 'A', 0};
    static const uint8_t too_long[] = {8, 3, 'A', 0};
    static const uint8_t wrong_type[] = {4, 2, 'A', 0};
    static const uint8_t odd[] = {5, 3, 'A', 0, 'B'};
    static const uint8_t tiny[] = {1, 3};
    char out[8];

    strcpy(out, "zzz");
    CHECK(usb_desc_string_to_utf8(NULL, 4, out, sizeof(out)) == 0);
    CHECK_STR(out, "");

    strcpy(out, "zzz");
    CHECK(string_exact(ok, 1, out, sizeof(out)) == 0);
    CHECK_STR(out, "");

    strcpy(out, "zzz");
    CHECK(string_exact(too_long, sizeof(too_long), out, sizeof(out)) == 0);
    CHECK_STR(out, "");

    strcpy(out, "zzz");
    CHECK(string_exact(wrong_type, sizeof(wrong_type), out, sizeof(out)) == 0);
    CHECK_STR(out, "");

    strcpy(out, "zzz");
    CHECK(string_exact(odd, sizeof(odd), out, sizeof(out)) == 0);
    CHECK_STR(out, "");

    strcpy(out, "zzz");
    CHECK(string_exact(tiny, sizeof(tiny), out, sizeof(out)) == 0);
    CHECK_STR(out, "");

    /* out_size 0: nothing is written, and out may be NULL. */
    strcpy(out, "zzz");
    CHECK(string_exact(ok, sizeof(ok), out, 0) == 0);
    CHECK_STR(out, "zzz");
    CHECK(string_exact(ok, sizeof(ok), NULL, 0) == 0);
}

static usb_desc_interface_t channel_setting(uint8_t number, uint8_t alt, uint8_t protocol)
{
    return (usb_desc_interface_t){
        .number = number, .alt_setting = alt, .class_code = 7, .subclass = 1, .protocol = protocol,
        .num_endpoints = 2,
        .endpoints = {{.address = 0x01, .attributes = 2, .max_packet_size = 64},
                      {.address = 0x82, .attributes = 2, .max_packet_size = 64}}};
}

/* The layout of the owner's DCP-T220, as read on 25 December 2026. */
static void test_find_channels(void)
{
    usb_desc_config_t cfg = {.num_interfaces = 6};
    cfg.interfaces[0] = channel_setting(0, 0, 2);
    cfg.interfaces[1] = channel_setting(0, 1, 4);
    cfg.interfaces[2] = channel_setting(1, 0, 2);
    cfg.interfaces[3] = channel_setting(1, 1, 4);
    cfg.interfaces[4] = channel_setting(1, 2, 4); /* a second setting of the same interface */
    cfg.interfaces[5] = channel_setting(2, 0, 2);

    uint8_t found[4] = {0};
    CHECK(usb_desc_find_channels(&cfg, found, 4) == 2);
    CHECK(found[0] == 1 && found[1] == 3);
    CHECK(usb_desc_find_channels(&cfg, found, 1) == 1);
    cfg.num_interfaces = 1;
    CHECK(usb_desc_find_channels(&cfg, found, 4) == 0);
}

int main(void)
{
    parses_printer_like_device();
    records_alternate_settings();
    ipp_needs_both_bulk_directions();
    other_devices_are_not_ipp_usb();
    skips_unknown_descriptors();
    masks_max_packet_size();
    rejects_non_config();
    flags_short_buffer();
    flags_short_buffer_at_every_length();
    flags_total_length_beyond_buffer();
    ignores_bytes_after_total_length();
    stops_on_zero_length_descriptor();
    stops_on_undersized_interface();
    stops_on_undersized_endpoint();
    flags_endpoint_before_any_interface();
    caps_interfaces();
    caps_endpoints();
    string_ascii();
    string_non_ascii();
    string_unpaired_surrogate();
    string_small_buffer();
    string_stops_at_embedded_nul();
    string_malformed();
    test_find_channels();
    CHECK_DONE();
}
