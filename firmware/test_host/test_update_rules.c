#include "check.h"
#include "update_rules.h"

#define SHA "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
#define NONCE "000102030405060708090a0b0c0d0eff"

static const uint8_t RANDOM[UPDATE_NONCE_BYTES] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 255};

static void test_hex(void)
{
    char text[9];
    uint8_t bytes[4];
    update_to_hex((const uint8_t[]){0x00, 0x9f, 0xa0, 0xff}, 4, text);
    CHECK_STR(text, "009fa0ff");
    CHECK(update_from_hex("009FA0ff", bytes, sizeof(bytes)) == 4);
    CHECK(bytes[0] == 0x00 && bytes[1] == 0x9f && bytes[2] == 0xa0 && bytes[3] == 0xff);
    CHECK(update_from_hex("", bytes, sizeof(bytes)) == 0);
    CHECK(update_from_hex("123", bytes, sizeof(bytes)) == 0);
    CHECK(update_from_hex("12g4", bytes, sizeof(bytes)) == 0);
    CHECK(update_from_hex("12 4", bytes, sizeof(bytes)) == 0);
    CHECK(update_from_hex("0011223344", bytes, sizeof(bytes)) == 0);
}

static void test_ticket_names_the_number_and_the_file(void)
{
    update_ticket_t t = {0};
    char text[160];
    update_ticket_issue(&t, RANDOM, 1000);
    CHECK_STR(t.nonce, NONCE);
    size_t n = update_ticket_use(&t, SHA, 2000, text, sizeof(text));
    CHECK(n == strlen(text));
    CHECK_STR(text, "printer-bridge-update\n" NONCE "\n" SHA "\n");
}

static void test_ticket_works_once_and_not_for_long(void)
{
    update_ticket_t t = {0};
    char text[160];
    CHECK(update_ticket_use(&t, SHA, 0, text, sizeof(text)) == 0);

    update_ticket_issue(&t, RANDOM, 1000);
    CHECK(update_ticket_use(&t, SHA, 1000, text, sizeof(text)) > 0);
    CHECK(update_ticket_use(&t, SHA, 1000, text, sizeof(text)) == 0);

    /* Also across the point where the clock starts again at 0. */
    update_ticket_issue(&t, RANDOM, UINT32_MAX - 10);
    CHECK(update_ticket_use(&t, SHA, UPDATE_TICKET_MS - 12, text, sizeof(text)) > 0);
    update_ticket_issue(&t, RANDOM, UINT32_MAX - 10);
    CHECK(update_ticket_use(&t, SHA, UPDATE_TICKET_MS + 5, text, sizeof(text)) == 0);
}

static void test_ticket_refuses_a_bad_hash(void)
{
    static const char *const BAD[] = {"", "00", SHA "00", "0011223344556677889\naabbccddeeff00112233445566778899aabbccddeeff"};
    char text[160];
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        update_ticket_t t = {0};
        update_ticket_issue(&t, RANDOM, 0);
        CHECK(update_ticket_use(&t, BAD[i], 0, text, sizeof(text)) == 0);
        CHECK(update_ticket_use(&t, SHA, 0, text, sizeof(text)) == 0); /* used up all the same */
    }
    update_ticket_t t = {0};
    char small[60];
    update_ticket_issue(&t, RANDOM, 0);
    CHECK(update_ticket_use(&t, SHA, 0, small, sizeof(small)) == 0);
}

static void test_trial_keeps_firmware_that_stays_reachable(void)
{
    update_trial_t t = {.started_ms = 500};
    CHECK(update_trial_check(&t, false, 1000) == UPDATE_TRIAL_WAIT);
    CHECK(update_trial_check(&t, true, 5000) == UPDATE_TRIAL_WAIT);
    CHECK(update_trial_check(&t, true, 5000 + UPDATE_STEADY_MS - 1) == UPDATE_TRIAL_WAIT);
    CHECK(update_trial_check(&t, false, 5000 + UPDATE_STEADY_MS) == UPDATE_TRIAL_WAIT);
    /* The wait starts again after a gap. */
    CHECK(update_trial_check(&t, true, 30000) == UPDATE_TRIAL_WAIT);
    CHECK(update_trial_check(&t, true, 30000 + UPDATE_STEADY_MS) == UPDATE_TRIAL_KEEP);
}

static void test_trial_goes_back_when_time_is_up(void)
{
    update_trial_t t = {.started_ms = 500};
    CHECK(update_trial_check(&t, false, 500 + UPDATE_TRIAL_MS - 1) == UPDATE_TRIAL_WAIT);
    CHECK(update_trial_check(&t, false, 500 + UPDATE_TRIAL_MS) == UPDATE_TRIAL_GO_BACK);

    /* Reachable at the last moment: it may finish proving itself. */
    update_trial_t late = {0};
    CHECK(update_trial_check(&late, true, UPDATE_TRIAL_MS - 1) == UPDATE_TRIAL_WAIT);
    CHECK(update_trial_check(&late, true, UPDATE_TRIAL_MS + 5) == UPDATE_TRIAL_WAIT);
    CHECK(update_trial_check(&late, true, UPDATE_TRIAL_MS - 1 + UPDATE_STEADY_MS) == UPDATE_TRIAL_KEEP);
}

int main(void)
{
    test_hex();
    test_ticket_names_the_number_and_the_file();
    test_ticket_works_once_and_not_for_long();
    test_ticket_refuses_a_bad_hash();
    test_trial_keeps_firmware_that_stays_reachable();
    test_trial_goes_back_when_time_is_up();
    CHECK_DONE();
}
