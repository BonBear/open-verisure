/**
 * @file test_poll_answer.cpp
 * @brief Host tests of poll_answer.h: the deadline check (incl. clock wrap) and the sealed packet
 *        (device ID, AES block that decrypts back to the plaintext, key wiped).
 */

#include "test.h"
#include "poll_answer.h"
#include <string.h>

TEST(poll_answer_in_time_boundaries) {
    uint32_t age = 0;
    CHECK(pollAnswerInTime(1000000u, 1000000u, 95, &age));
    CHECK_EQ(age, 0);
    CHECK(pollAnswerInTime(1095000u, 1000000u, 95, &age));        // exactly at the limit
    CHECK_EQ(age, 95000);
    CHECK(!pollAnswerInTime(1095001u, 1000000u, 95, &age));       // 1 us too late
    CHECK(pollAnswerInTime(50000u, 0xFFFFF000u, 95, &age));         // micros() wrapped
    CHECK_EQ(age, 50000u + 0x1000u);
    CHECK(pollAnswerInTime(0u, 0u, 0));                             // age pointer optional
    CHECK(!pollAnswerInTime(5u, 0u, 0));
}

TEST(poll_answer_seal_layout_and_key_wipe) {
    uint8_t key[16], keyCopy[16], plain[16], pkt[POLL_ANSWER_PACKET_LEN];
    for (int i = 0; i < 16; i++) {
        key[i] = (uint8_t)(0x10 + i);
        plain[i] = (uint8_t)(0xA0 + i);
    }
    memcpy(keyCopy, key, 16);
    memset(pkt, 0xEE, sizeof(pkt));
    REQUIRE(pollAnswerSeal("2K79A65A", key, plain, pkt));
    CHECK(memcmp(pkt, "2K79A65A", 8) == 0);
    for (int i = 0; i < 16; i++) CHECK_EQ(key[i], 0);               // key wiped
    uint8_t back[16];
    REQUIRE(cryptoDecryptPayload(keyCopy, &pkt[8], back));
    CHECK(memcmp(back, plain, 16) == 0);                            // AES block round-trips
    CHECK(memcmp(&pkt[8], plain, 16) != 0);                         // and is not the plaintext
}
