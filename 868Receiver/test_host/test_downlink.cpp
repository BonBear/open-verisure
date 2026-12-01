/**
 * @file test_downlink.cpp
 * @brief Host tests of downlink.cpp: picture commands and the camera's ACK bit.
 *
 * The camera's poll carries DOWNLINK_STATE_ACK while the last answer it received carried a
 * picture command; any other answer clears it. The model below behaves like that, so the tests
 * can lose answers on purpose.
 */

#include "test.h"
#include "downlink.h"
#include "radio_task.h"

namespace {

struct CameraModel {
    bool ack = false;
    uint8_t got = 0;      // last picture command the camera received

    /** One poll: the gateway's answer, which the camera receives unless 'lost'. */
    uint8_t poll(bool lost = false) {
        uint16_t first;
        uint32_t map;
        uint8_t cmd = downlinkCommandForPoll("CAMERA01", ack ? DOWNLINK_STATE_ACK : 0, &first, &map);
        if (!lost) {
            ack = (cmd >= 0xD1 && cmd <= 0xD6) || cmd == 0xE8;
            if (ack) got = cmd;
        }
        return cmd;
    }
};

}  // namespace

TEST(downlink_command_sent_and_cleared_by_its_ack) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD1));
    CHECK_EQ(c.poll(), 0xD1);
    CHECK_EQ(c.got, 0xD1);
    CHECK_EQ(c.poll(), 0);              // the ACK clears it: no second picture
}

TEST(downlink_command_repeated_until_acknowledged) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD2));
    CHECK_EQ(c.poll(true), 0xD2);       // answer lost
    CHECK_EQ(c.poll(true), 0xD2);       // lost again
    CHECK_EQ(c.poll(), 0xD2);           // arrives
    CHECK_EQ(c.poll(), 0);
}

// Review 2026-11-19: an ACK left over from an older command must not clear a newer command whose
// answer was lost. A new command only goes out in the answer to a poll without the ACK bit.
TEST(downlink_leftover_ack_does_not_clear_a_newer_command) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD1));
    CHECK_EQ(c.poll(), 0xD1);           // A arrives, the camera's ACK is set
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD4));   // B replaces A before A's ACK came in
    CHECK_EQ(c.poll(), 0);              // the poll still reports an ACK: an answer without a command
    CHECK_EQ(c.poll(true), 0xD4);       // ACK clear now: B goes out, but this answer is lost
    CHECK_EQ(c.poll(), 0xD4);           // no ACK for B yet: B again, and it arrives
    CHECK_EQ(c.got, 0xD4);
    CHECK_EQ(c.poll(), 0);              // B's own ACK clears it
}

TEST(downlink_leftover_ack_after_a_lost_empty_answer) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD1));
    CHECK_EQ(c.poll(), 0xD1);
    CHECK_EQ(c.poll(true), 0);          // A acknowledged; the empty answer is lost, so the ACK stays
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD5));
    CHECK_EQ(c.poll(), 0);              // the leftover ACK holds B back for one poll
    CHECK_EQ(c.poll(true), 0xD5);       // sent, lost
    CHECK_EQ(c.poll(), 0xD5);           // not cleared by a stale ACK: sent again
    CHECK_EQ(c.got, 0xD5);
}

TEST(downlink_resend_request_goes_out_once) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestResend("CAMERA01", 100, 0x5));
    uint16_t first = 0;
    uint32_t map = 0;
    CHECK_EQ(downlinkCommandForPoll("CAMERA01", 0, &first, &map), DOWNLINK_CMD_RESEND);
    CHECK_EQ(first, 100);
    CHECK_EQ(map, 0x5);
    CHECK_EQ(downlinkCommandForPoll("CAMERA01", 0, &first, &map), 0);
}

// Bench 2026-11-20: a new picture command must not go out before a pending resend request, or the
// camera takes the answer as the acknowledgement of the open picture and it ends with holes.
TEST(downlink_resend_goes_before_an_unsent_command) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD3));
    REQUIRE(downlinkRequestResend("CAMERA01", 184, 0x3));
    uint16_t first = 0;
    uint32_t map = 0;
    CHECK_EQ(downlinkCommandForPoll("CAMERA01", 0, &first, &map), DOWNLINK_CMD_RESEND);
    CHECK_EQ(first, 184);
    CHECK_EQ(map, 0x3);
    CHECK_EQ(c.poll(), 0xD3);           // the next ACK-free poll gets the command
    CHECK_EQ(c.poll(), 0);
}

// Also a command already sent (no ACK yet: the camera did not receive it) waits for the resend.
TEST(downlink_resend_goes_before_a_sent_command) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD3));
    CHECK_EQ(c.poll(true), 0xD3);       // sent, answer lost: no ACK yet
    REQUIRE(downlinkRequestResend("CAMERA01", 24, 0x1));
    uint16_t first = 0;
    uint32_t map = 0;
    CHECK_EQ(downlinkCommandForPoll("CAMERA01", 0, &first, &map), DOWNLINK_CMD_RESEND);
    CHECK_EQ(first, 24);
    CHECK_EQ(map, 0x1);
    CHECK_EQ(c.poll(), 0xD3);           // the next ACK-free poll gets the command
    CHECK_EQ(c.poll(), 0);              // its ACK clears it
}

// The bench sequence of 2026-11-20 (D1 full picture with holes, D3 queued meanwhile).
TEST(downlink_bench_sequence_resend_rounds_before_the_queued_command) {
    downlinkInit();
    CameraModel c;
    uint16_t first = 0;
    uint32_t map = 0;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD1));
    CHECK_EQ(c.poll(), 0xD1);           // delivered, the camera's ACK is set
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD3));   // replaces D1 in the slot
    REQUIRE(downlinkRequestResend("CAMERA01", 24, 0x3));
    CHECK_EQ(downlinkCommandForPoll("CAMERA01", DOWNLINK_STATE_ACK, &first, &map), DOWNLINK_CMD_RESEND);
    CHECK_EQ(first, 24);
    CHECK_EQ(map, 0x3);
    c.ack = false;                      // a 0xF0 answer clears the camera's ACK
    REQUIRE(downlinkRequestResend("CAMERA01", 184, 0x3));   // round 2
    CHECK_EQ(c.poll(), DOWNLINK_CMD_RESEND);
    CHECK_EQ(c.poll(), 0xD3);           // no ACK in the poll: the command goes out now
    CHECK_EQ(c.poll(), 0);              // the poll with D3's ACK clears it
}

TEST(downlink_cancel_resend_keeps_the_command_and_frees_the_slot) {
    downlinkInit();
    CameraModel c;
    REQUIRE(downlinkRequestPicture("CAMERA01", 0xD3));
    REQUIRE(downlinkRequestResend("CAMERA01", 10, 0x1));
    downlinkCancelResend("CAMERA01");
    CHECK(!downlinkResendPending("CAMERA01"));
    CHECK_EQ(c.poll(), 0xD3);           // the command is untouched
    downlinkInit();
    REQUIRE(downlinkRequestResend("CAMERA01", 10, 0x1));
    downlinkCancelResend("CAMERA01");
    CHECK_EQ(c.poll(), 0);              // nothing left to send
}

TEST(downlink_rejects_unknown_commands) {
    downlinkInit();
    CHECK(!downlinkRequestPicture("CAMERA01", 0xD0));
    CHECK(!downlinkRequestPicture("CAMERA01", 0xD7));
    CHECK(downlinkRequestPicture("CAMERA01", 0xE8));      // HOLD (service)
}

TEST(downlink_build_plain_pch_flags_and_resend) {
    uint8_t plain[16];

    // Non-resend without flags: bytes [8..13] are zero
    downlinkBuildPlain(0x12345678UL, true, 0, 0xABCD, 0x11223344UL, plain);
    CHECK_EQ(plain[0], 'D');
    CHECK_EQ(plain[1], 'L');
    CHECK_EQ(plain[2], 0x12);
    CHECK_EQ(plain[3], 0x34);
    CHECK_EQ(plain[4], 0x56);
    CHECK_EQ(plain[5], 0x78);
    CHECK_EQ(plain[6], 1);
    CHECK_EQ(plain[7], 0);
    for (int i = 8; i <= 13; i++) CHECK_EQ(plain[i], 0);
    CHECK_EQ(plain[14], 'V');
    CHECK_EQ(plain[15], 'S');

    // Non-resend with DL_FLAG_PCH: [8] = flags, [9] = channel, [10..13] = 0
    downlinkBuildPlain(0x00000102UL, false, 0xD1, 0, 0, plain, DL_FLAG_PCH, DL_PCH_CH_869525);
    CHECK_EQ(plain[6], 0);
    CHECK_EQ(plain[7], 0xD1);
    CHECK_EQ(plain[8], DL_FLAG_PCH);
    CHECK_EQ(plain[9], DL_PCH_CH_869525);
    for (int i = 10; i <= 13; i++) CHECK_EQ(plain[i], 0);

    // Non-resend with DL_FLAG_TOKEN | DL_FLAG_PCH + non-zero channel
    downlinkBuildPlain(1, true, 0, 0, 0, plain, DL_FLAG_TOKEN | DL_FLAG_PCH | DL_FLAG_GRANT, 2);
    CHECK_EQ(plain[8], DL_FLAG_TOKEN | DL_FLAG_PCH | DL_FLAG_GRANT);
    CHECK_EQ(plain[9], 2);
    for (int i = 10; i <= 13; i++) CHECK_EQ(plain[i], 0);

    // Non-resend without DL_FLAG_PCH: channel byte [9] stays 0 even if channel arg != 0
    downlinkBuildPlain(1, true, 0, 0, 0, plain, DL_FLAG_TOKEN | DL_FLAG_HOLD, 3);
    CHECK_EQ(plain[8], DL_FLAG_TOKEN | DL_FLAG_HOLD);
    CHECK_EQ(plain[9], 0);

    // Resend (0xF0): [8..9] = first (BE), [10..13] = map (LE), flags/channel must NOT overwrite them
    downlinkBuildPlain(0xAABBCCDDUL, true, DOWNLINK_CMD_RESEND, 0x1234, 0xA5B6C7D8UL, plain,
                       DL_FLAG_TOKEN | DL_FLAG_PCH | DL_FLAG_GRANT, 5);
    CHECK_EQ(plain[7], DOWNLINK_CMD_RESEND);
    CHECK_EQ(plain[8], 0x12);
    CHECK_EQ(plain[9], 0x34);
    CHECK_EQ(plain[10], 0xD8);
    CHECK_EQ(plain[11], 0xC7);
    CHECK_EQ(plain[12], 0xB6);
    CHECK_EQ(plain[13], 0xA5);
    CHECK_EQ(plain[14], 'V');
    CHECK_EQ(plain[15], 'S');

    // Siren ON (0xA1): [8] = clamped duration (0..180 s), [9] = tone (0..5), [10..13] = 0
    downlinkBuildPlain(0x01020304UL, false, DOWNLINK_CMD_SIREN_ON, 60, 0, plain);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(plain[8], 60);
    for (int i = 9; i <= 13; i++) CHECK_EQ(plain[i], 0);
    CHECK_EQ(plain[14], 'V');
    CHECK_EQ(plain[15], 'S');

    downlinkBuildPlain(0x01020304UL, true, DOWNLINK_CMD_SIREN_ON, 250, 0, plain, DL_FLAG_PCH, 2);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(plain[8], DOWNLINK_SIREN_MAX_SEC);
    CHECK_EQ(plain[9], 2);
    for (int i = 10; i <= 13; i++) CHECK_EQ(plain[i], 0);

    // Clamp > DOWNLINK_SIREN_MAX_SEC before narrowing to uint8_t (260 -> 180, not 4)
    downlinkBuildPlain(0x01020304UL, true, DOWNLINK_CMD_SIREN_ON, 260, 0, plain, DL_FLAG_PCH, 2);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(plain[8], DOWNLINK_SIREN_MAX_SEC);
    CHECK_EQ(plain[9], 2);
    for (int i = 10; i <= 13; i++) CHECK_EQ(plain[i], 0);

    downlinkBuildPlain(0x01020304UL, false, DOWNLINK_CMD_SIREN_ON, 0, 0, plain, 0, 1);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(plain[8], 0);
    CHECK_EQ(plain[9], 1);
    for (int i = 10; i <= 13; i++) CHECK_EQ(plain[i], 0);

    // Invalid tone > DOWNLINK_SIREN_MAX_TONE clamps to 0 (alarm)
    downlinkBuildPlain(0x01020304UL, false, DOWNLINK_CMD_SIREN_ON, 10, 0, plain, 0, 9);
    CHECK_EQ(plain[8], 10);
    CHECK_EQ(plain[9], 0);
}

TEST(downlink_siren_on_off_duration_clamping_and_ack_clearing) {
    downlinkInit();
    uint16_t first = 0;
    uint32_t map = 0;

    // Invalid IDs rejected
    CHECK(!downlinkRequestSiren(nullptr, true, 60));
    CHECK(!downlinkRequestSiren("", true, 60));

    // Duration 0 defaults to 60 s; lost answer retries; ACK clears it
    REQUIRE(downlinkRequestSiren("2S5F554X", true, 0));
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(first, 60);
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(first, 60);
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", DOWNLINK_STATE_ACK, &first, &map), 0);

    // Duration > 180 clamps to DOWNLINK_SIREN_MAX_SEC (180)
    REQUIRE(downlinkRequestSiren("2S5F554X", true, 250));
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(first, DOWNLINK_SIREN_MAX_SEC);
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", DOWNLINK_STATE_ACK, &first, &map), 0);

    // Leftover ACK holds OFF for one poll, then sends OFF, then ACK clears OFF
    REQUIRE(downlinkRequestSiren("2S5F554X", true, 60));
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    REQUIRE(downlinkRequestSiren("2S5F554X", false));
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", DOWNLINK_STATE_ACK, &first, &map), 0);
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_OFF);
    CHECK_EQ(first, 0);
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", DOWNLINK_STATE_ACK, &first, &map), 0);
}

TEST(downlink_siren_tone_queueing_and_out9_encoding) {
    downlinkInit();
    uint16_t first = 0;
    uint32_t map = 0;
    uint8_t plain[16];

    // Tone 1 (ding_dong) with duration 0 preserves dur=0 so firmware chooses 1-shot duration
    REQUIRE(downlinkRequestSiren("2S5F554X", true, 0, 1));
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ((uint8_t)(first & 0xFFU), 0);
    CHECK_EQ((uint8_t)(first >> 8), 1);
    downlinkBuildPlain(1, false, DOWNLINK_CMD_SIREN_ON, (uint8_t)(first & 0xFFU), map, plain, 0,
                       (uint8_t)(first >> 8));
    CHECK_EQ(plain[8], 0);
    CHECK_EQ(plain[9], 1);
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", DOWNLINK_STATE_ACK, &first, &map), 0);

    // Tone 5 (tone) with explicit duration 15 s
    REQUIRE(downlinkRequestSiren("2S5F554X", true, 15, 5));
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ((uint8_t)(first & 0xFFU), 15);
    CHECK_EQ((uint8_t)(first >> 8), 5);
    downlinkBuildPlain(2, true, DOWNLINK_CMD_SIREN_ON, (uint8_t)(first & 0xFFU), map, plain, 0,
                       (uint8_t)(first >> 8));
    CHECK_EQ(plain[8], 15);
    CHECK_EQ(plain[9], 5);
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", DOWNLINK_STATE_ACK, &first, &map), 0);

    // Unknown tone (> 5) falls back to tone 0 (alarm) with default 60 s when duration == 0
    REQUIRE(downlinkRequestSiren("2S5F554X", true, 0, 99));
    CHECK_EQ(downlinkCommandForPoll("2S5F554X", 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ((uint8_t)(first & 0xFFU), 60);
    CHECK_EQ((uint8_t)(first >> 8), 0);
    downlinkBuildPlain(3, false, DOWNLINK_CMD_SIREN_ON, (uint8_t)(first & 0xFFU), map, plain, 0,
                       (uint8_t)(first >> 8));
    CHECK_EQ(plain[8], 60);
    CHECK_EQ(plain[9], 0);
}

TEST(downlink_supports_sixteen_concurrent_devices) {
    downlinkInit();
    const char* ids[DOWNLINK_MAX_DEVICES] = {
        "2NCE0001", "2NCE0002", "2NCE0003", "2NCE0004",
        "2S5F0001", "2S5F0002", "2S5F0003", "2S5F0004",
        "5MKE0001", "5MKE0002", "5MKE0003", "5MKE0004",
        "5MKE0005", "5MKE0006", "5MKE0007", "5MKE0008",
    };
    for (int i = 0; i < 4; i++) {
        REQUIRE(downlinkRequestPicture(ids[i], 0xD1));
    }
    for (int i = 4; i < 8; i++) {
        REQUIRE(downlinkRequestSiren(ids[i], true, (uint8_t)(10 + i), (uint8_t)(i - 3)));
    }
    for (int i = 8; i < DOWNLINK_MAX_DEVICES; i++) {
        REQUIRE(downlinkRequestSmokePlay(ids[i], (uint8_t)(i - 6), 2, 3));
    }
    // 17th distinct device is rejected while all 16 slots are occupied
    CHECK(!downlinkRequestSiren("2S5F0005", true, 30, 0));
    CHECK(!downlinkRequestSmokePlay("5MKE0009", 1, 1, 2));

    uint16_t first = 0;
    uint32_t map = 0;
    uint8_t sSound = 0, sRep = 0, sInt = 0;
    for (int i = 0; i < 4; i++) {
        CHECK_EQ(downlinkCommandForPoll(ids[i], 0, &first, &map), 0xD1);
        CHECK_EQ(downlinkCommandForPoll(ids[i], DOWNLINK_STATE_ACK, &first, &map), 0);
    }
    for (int i = 4; i < 8; i++) {
        CHECK_EQ(downlinkCommandForPoll(ids[i], 0, &first, &map), DOWNLINK_CMD_SIREN_ON);
        CHECK_EQ((uint8_t)(first & 0xFFU), (uint8_t)(10 + i));
        CHECK_EQ((uint8_t)(first >> 8), (uint8_t)(i - 3));
        CHECK_EQ(downlinkCommandForPoll(ids[i], DOWNLINK_STATE_ACK, &first, &map), 0);
    }
    for (int i = 8; i < DOWNLINK_MAX_DEVICES; i++) {
        CHECK_EQ(downlinkCommandForPoll(ids[i], 0, &first, &map, &sSound, &sRep, &sInt),
                 DOWNLINK_CMD_SMOKE_PLAY);
        CHECK_EQ(sSound, (uint8_t)(i - 6));
        CHECK_EQ(sRep, 2);
        CHECK_EQ(sInt, 3);
        CHECK_EQ(map, 0u);
        CHECK_EQ(downlinkCommandForPoll(ids[i], DOWNLINK_STATE_ACK, &first, &map), 0);
    }
    // Slots freed after ACK
    CHECK(downlinkRequestSiren("2S5F0005", true, 30, 0));
    CHECK(downlinkRequestSmokePlay("5MKE0009", 11, 1, 2));
}

TEST(downlink_build_plain_siren_fast_wake_flags) {
    uint8_t plain[16];

    // Siren idle poll (cmd == 0): out[10] carries fast_wake flags, out[11..13] == 0
    downlinkBuildPlain(0x11223344UL, false, 0, 0, 0, plain, 0, 0,
                       DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON);
    CHECK_EQ(plain[7], 0);
    CHECK_EQ(plain[8], 0);
    CHECK_EQ(plain[9], 0);
    CHECK_EQ(plain[10], DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON);
    for (int i = 11; i <= 13; i++) CHECK_EQ(plain[i], 0);

    // Siren ON (0xA1): out[8]=dur, out[9]=tone, out[10]=sirenFlags
    downlinkBuildPlain(0x11223345UL, true, DOWNLINK_CMD_SIREN_ON, 15, 0, plain, 0, 2,
                       DL_SFLAG_FAST_WAKE_VALID);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SIREN_ON);
    CHECK_EQ(plain[8], 15);
    CHECK_EQ(plain[9], 2);
    CHECK_EQ(plain[10], DL_SFLAG_FAST_WAKE_VALID);
    for (int i = 11; i <= 13; i++) CHECK_EQ(plain[i], 0);

    // Siren OFF (0xA0): out[10]=sirenFlags
    downlinkBuildPlain(0x11223346UL, false, DOWNLINK_CMD_SIREN_OFF, 0, 0, plain, 0, 0,
                       DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SIREN_OFF);
    CHECK_EQ(plain[10], DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON);

    // Camera poll (default sirenFlags=0) keeps out[10] == 0
    downlinkBuildPlain(0x11223347UL, true, 0xD2, 0, 0, plain, DL_FLAG_TOKEN | DL_FLAG_PCH, 0);
    CHECK_EQ(plain[10], 0);

    // Resend (0xF0): bitmap in out[10..13] is NOT overwritten by sirenFlags
    downlinkBuildPlain(0x11223348UL, true, DOWNLINK_CMD_RESEND, 0x0040, 0xAABBCCDDUL, plain,
                       DL_FLAG_PCH, 0, DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON);
    CHECK_EQ(plain[10], 0xDD);
    CHECK_EQ(plain[11], 0xCC);
    CHECK_EQ(plain[12], 0xBB);
    CHECK_EQ(plain[13], 0xAA);
}

TEST(downlink_siren_fast_wake_nvs_persistence) {
    downlinkInit();

    // Default is false; invalid IDs stay false safely
    CHECK(!downlinkGetSirenFastWake("2S5F554X"));
    CHECK(!downlinkGetSirenFastWake(nullptr));
    CHECK(!downlinkGetSirenFastWake(""));
    CHECK(!downlinkGetSirenFastWake("SHORT"));
    downlinkSetSirenFastWake(nullptr, true);
    downlinkSetSirenFastWake("SHORT", true);

    // Persist ON and survive simulated gateway reboot (downlinkInit without wiping NVS)
    downlinkSetSirenFastWake("2S5F554X", true);
    CHECK(downlinkGetSirenFastWake("2S5F554X"));
    downlinkInit();
    CHECK(downlinkGetSirenFastWake("2S5F554X"));

    // Persist OFF and survive simulated reboot
    downlinkSetSirenFastWake("2S5F554X", false);
    CHECK(!downlinkGetSirenFastWake("2S5F554X"));
    downlinkInit();
    CHECK(!downlinkGetSirenFastWake("2S5F554X"));

    // Multiple sirens (up to 8 cached)
    const char* ids[8] = {
        "2S5F0001", "2S5F0002", "2S5F0003", "2S5F0004",
        "2S5F0005", "2S5F0006", "2S5F0007", "2S5F0008",
    };
    for (int i = 0; i < 8; i++) {
        downlinkSetSirenFastWake(ids[i], (i % 2) == 0);
    }
    downlinkInit();
    for (int i = 0; i < 8; i++) {
        CHECK_EQ(downlinkGetSirenFastWake(ids[i]), (i % 2) == 0);
    }
}

TEST(radio_wor_id_hash_parity) {
    // Exact FNV-1a 32-bit parity check for "2S5F554X"
    const char* id = "2S5F554X";
    uint32_t h = 2166136261UL;
    for (uint8_t i = 0; i < 8; i++) {
        h ^= (uint8_t)id[i];
        h *= 16777619UL;
    }
    uint8_t expectAddr = (uint8_t)((h ^ (h >> 8)) & 0xFFU);
    if (expectAddr == 0U || expectAddr == 0xFFU) expectAddr ^= 0x5AU;
    const uint16_t expectTag = (uint16_t)(h >> 16);

    uint8_t addr8 = 0;
    uint16_t tag16 = 0;
    radioWorIdHash(id, &addr8, &tag16);
    CHECK_EQ(addr8, expectAddr);
    CHECK_EQ(tag16, expectTag);
    CHECK(addr8 != 0x00U && addr8 != 0xFFU);

    uint8_t addr2 = 0;
    uint16_t tag2 = 0;
    radioWorIdHash("2S5F554Y", &addr2, &tag2);
    CHECK(addr2 != 0x00U && addr2 != 0xFFU);
    CHECK(addr2 != addr8 || tag2 != tag16);

    // Null-safe
    radioWorIdHash(nullptr, &addr2, &tag2);
    CHECK(addr2 != 0x00U && addr2 != 0xFFU);
}

TEST(downlink_smoke_play_stop_clamping_ack_and_pending) {
    downlinkInit();
    uint16_t first = 0;
    uint32_t map = 0;
    uint8_t sound = 0, rep = 0, itv = 0;

    // Invalid IDs and sound IDs rejected
    CHECK(!downlinkRequestSmokePlay(nullptr, 1));
    CHECK(!downlinkRequestSmokePlay("", 1));
    CHECK(!downlinkRequestSmokePlay("5MKE0001", 0));
    CHECK(!downlinkRequestSmokePlay("5MKE0001", 15));
    CHECK(!downlinkRequestSmokeStop(nullptr));
    CHECK(!downlinkRequestSmokeStop(""));
    CHECK(!downlinkHasPendingSmokePlay("5MKE0001"));

    // Clamping repeats (1..60) and intervalSec (1..60)
    REQUIRE(downlinkRequestSmokePlay("5MKE0001", 2, 0, 0));
    CHECK(downlinkHasPendingSmokePlay("5MKE0001"));
    CHECK_EQ(downlinkCommandForPoll("5MKE0001", 0, &first, &map, &sound, &rep, &itv),
             DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(sound, 2);
    CHECK_EQ(rep, 1);
    CHECK_EQ(itv, 1);
    CHECK_EQ(map, 0u);
    CHECK(downlinkHasPendingSmokePlay("5MKE0001"));   // still pending until ACK

    // Lost answer re-sends; ACK clears it
    CHECK_EQ(downlinkCommandForPoll("5MKE0001", 0, &first, &map, &sound, &rep, &itv),
             DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(downlinkCommandForPoll("5MKE0001", DOWNLINK_STATE_ACK, &first, &map, &sound, &rep, &itv), 0);
    CHECK(!downlinkHasPendingSmokePlay("5MKE0001"));

    // Upper bounds clamped to 60
    REQUIRE(downlinkRequestSmokePlay("5MKE0001", 14, 99, 120));
    CHECK_EQ(downlinkCommandForPoll("5MKE0001", 0, &first, &map, &sound, &rep, &itv),
             DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(sound, 14);
    CHECK_EQ(rep, 60);
    CHECK_EQ(itv, 60);

    // Leftover ACK holds STOP back for one poll, then sends STOP, then ACK clears STOP
    REQUIRE(downlinkRequestSmokeStop("5MKE0001"));
    CHECK(!downlinkHasPendingSmokePlay("5MKE0001"));
    CHECK_EQ(downlinkCommandForPoll("5MKE0001", DOWNLINK_STATE_ACK, &first, &map, &sound, &rep, &itv), 0);
    CHECK_EQ(downlinkCommandForPoll("5MKE0001", 0, &first, &map, &sound, &rep, &itv),
             DOWNLINK_CMD_SMOKE_STOP);
    CHECK_EQ(sound, 0);
    CHECK_EQ(rep, 0);
    CHECK_EQ(itv, 0);
    CHECK_EQ(downlinkCommandForPoll("5MKE0001", DOWNLINK_STATE_ACK, &first, &map), 0);

    // Pending TTL (15 min) drops undelivered smoke play
    REQUIRE(downlinkRequestSmokePlay("5MKE0001", 5, 3, 2));
    CHECK(downlinkHasPendingSmokePlay("5MKE0001"));
    hostAdvanceMillis(15UL * 60UL * 1000UL + 1UL);
    CHECK(!downlinkHasPendingSmokePlay("5MKE0001"));
}

TEST(downlink_build_plain_smoke_play_and_stop) {
    uint8_t plain[16];

    // Smoke PLAY (0xA3): [8]=sound, [9]=repeats, [10]=fast_wake flags, [11]=interval, [12..13]=0
    downlinkBuildPlain(0x01020304UL, true, DOWNLINK_CMD_SMOKE_PLAY, 0, 0, plain,
                       2, 4, DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON, 2);
    CHECK_EQ(plain[0], 'D');
    CHECK_EQ(plain[1], 'L');
    CHECK_EQ(plain[2], 0x01);
    CHECK_EQ(plain[3], 0x02);
    CHECK_EQ(plain[4], 0x03);
    CHECK_EQ(plain[5], 0x04);
    CHECK_EQ(plain[6], 1);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(plain[8], 2);
    CHECK_EQ(plain[9], 4);
    CHECK_EQ(plain[10], DL_SFLAG_FAST_WAKE_VALID | DL_SFLAG_FAST_WAKE_ON);
    CHECK_EQ(plain[11], 2);
    CHECK_EQ(plain[12], 0);
    CHECK_EQ(plain[13], 0);
    CHECK_EQ(plain[14], 'V');
    CHECK_EQ(plain[15], 'S');

    // Smoke STOP (0xA2): [8]=0, [9]=0, [10]=fast_wake flags, [11..13]=0
    downlinkBuildPlain(0x01020305UL, false, DOWNLINK_CMD_SMOKE_STOP, 0, 0, plain,
                       0, 0, DL_SFLAG_FAST_WAKE_VALID, 0);
    CHECK_EQ(plain[6], 0);
    CHECK_EQ(plain[7], DOWNLINK_CMD_SMOKE_STOP);
    CHECK_EQ(plain[8], 0);
    CHECK_EQ(plain[9], 0);
    CHECK_EQ(plain[10], DL_SFLAG_FAST_WAKE_VALID);
    CHECK_EQ(plain[11], 0);
    CHECK_EQ(plain[12], 0);
    CHECK_EQ(plain[13], 0);
}

TEST(downlink_smoke_fast_wake_nvs_persistence_and_16_devices) {
    downlinkInit();
    char id[24];
    for (int i = 0; i < 16; i++) {
        snprintf(id, sizeof(id), "5MKE00%02d", i);
        downlinkSetSmokeFastWake(id, (i % 3) == 0);
    }
    downlinkInit();
    for (int i = 0; i < 16; i++) {
        snprintf(id, sizeof(id), "5MKE00%02d", i);
        CHECK_EQ(downlinkGetSmokeFastWake(id), (i % 3) == 0);
        CHECK_EQ(downlinkGetFastWake(id), (i % 3) == 0);
    }
}

TEST(downlink_smoke_language_nvs_persistence_and_encoding) {
    downlinkInit();
    uint16_t first = 0;
    uint32_t map = 0;
    uint8_t sound = 0, rep = 0, itv = 0, lang = 0;
    uint8_t plain[16];

    // Default is 1 (Swedish)
    CHECK_EQ(downlinkGetSmokeLanguage("5MKE0001"), DOWNLINK_SMOKE_DEFAULT_LANG);

    // Invalid >= 16 rejected without altering NVS
    downlinkSetSmokeLanguage("5MKE0001", 16);
    CHECK_EQ(downlinkGetSmokeLanguage("5MKE0001"), DOWNLINK_SMOKE_DEFAULT_LANG);
    downlinkSetSmokeLanguage("5MKE0001", 255);
    CHECK_EQ(downlinkGetSmokeLanguage("5MKE0001"), DOWNLINK_SMOKE_DEFAULT_LANG);

    // Persist 0..15 across downlinkInit() for 16 devices alongside fw_<id> without collision
    char id[24];
    for (int i = 0; i < 16; i++) {
        snprintf(id, sizeof(id), "5MKE00%02d", i);
        downlinkSetSmokeFastWake(id, (i % 2) == 0);
        downlinkSetSmokeLanguage(id, (uint8_t)i);
    }
    downlinkInit();
    for (int i = 0; i < 16; i++) {
        snprintf(id, sizeof(id), "5MKE00%02d", i);
        CHECK_EQ(downlinkGetSmokeFastWake(id), (i % 2) == 0);
        CHECK_EQ(downlinkGetSmokeLanguage(id), (uint8_t)i);
    }

    // Setting language first on a fresh cache must not clobber persisted fw_<id>
    downlinkInit();
    downlinkSetSmokeLanguage("5MKE0002", 7);
    CHECK_EQ(downlinkGetSmokeFastWake("5MKE0002"), true);
    CHECK_EQ(downlinkGetSmokeLanguage("5MKE0002"), 7);

    // 0xFF resolves NVS; explicit override does not alter NVS; invalid lang rejected
    CHECK(!downlinkRequestSmokePlay("5MKE0002", 2, 1, 2, 16));
    REQUIRE(downlinkRequestSmokePlay("5MKE0002", 2, 1, 2, DOWNLINK_SMOKE_LANG_CONFIGURED));
    CHECK_EQ(downlinkCommandForPoll("5MKE0002", 0, &first, &map, &sound, &rep, &itv, &lang),
             DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(lang, 7);
    CHECK_EQ(downlinkCommandForPoll("5MKE0002", DOWNLINK_STATE_ACK, &first, &map), 0);

    REQUIRE(downlinkRequestSmokePlay("5MKE0002", 2, 1, 2, 14));
    CHECK_EQ(downlinkCommandForPoll("5MKE0002", 0, &first, &map, &sound, &rep, &itv, &lang),
             DOWNLINK_CMD_SMOKE_PLAY);
    CHECK_EQ(lang, 14);
    CHECK_EQ(downlinkGetSmokeLanguage("5MKE0002"), 7);

    // downlinkBuildPlain writes 0x80 | lang when <= 15, else 0
    downlinkBuildPlain(1, false, DOWNLINK_CMD_SMOKE_PLAY, 0, 0, plain, 2, 1, 0, 2, 0);
    CHECK_EQ(plain[12], DL_SMOKE_LANG_VALID | 0);
    downlinkBuildPlain(1, false, DOWNLINK_CMD_SMOKE_PLAY, 0, 0, plain, 2, 1, 0, 2, 15);
    CHECK_EQ(plain[12], DL_SMOKE_LANG_VALID | 15);
    downlinkBuildPlain(1, false, DOWNLINK_CMD_SMOKE_PLAY, 0, 0, plain, 2, 1, 0, 2, DOWNLINK_SMOKE_LANG_CONFIGURED);
    CHECK_EQ(plain[12], 0);
}
