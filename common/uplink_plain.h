/*
 * The 16-byte plaintext of the 24-byte uplink packet, shared by every device firmware (door
 * sensor and camera on the CC1110 with SDCC, siren on the MSP430, smoke detector on the EFR32)
 * and the gateway's host tests. Format: documentation/cryptography_and_protocol.md.
 *
 *   [0]  counter bits 15..8     [1]  counter bits 7..0      [2]  flags
 *   [3]  battery %              [4]  battery mV high byte   [5]  battery mV low byte
 *   [6..9]  first 4 characters of the device ID (echo, checked by the gateway)
 *   [10..11] 'V' 'S' (magic)    [12..13] device bytes (door: port states, others: type, arg)
 *   [14] counter bits 23..16    [15] counter bits 31..24 (flags bit 5: persistent counter)
 *
 * A macro, not a function: SDCC would give a non-reentrant function its 8 parameters in static
 * RAM (the door sensor builds with --model-small, where internal RAM is short), and expanded it
 * compiles to the same code as the assignments it replaced. Every argument is evaluated once
 * per use (plain 16 times, ctr and id 4 times, mv twice): pass plain variables or constants, no
 * expressions with side effects. ctr is widened to 32 bits before the shifts, so a narrower
 * counter cannot shift by its full width. The device bytes d12 and d13 are each read exactly
 * once, after plain[0..11] (the door sensor passes its port registers P0 and P1).
 */
#ifndef UPLINK_PLAIN_H
#define UPLINK_PLAIN_H

#define UPLINK_PLAIN_FILL(plain, ctr, flags, pct, mv, id, d12, d13) do { \
        (plain)[0]  = (uint8_t)((uint32_t)(ctr) >> 8);                   \
        (plain)[1]  = (uint8_t)(ctr);                                    \
        (plain)[2]  = (uint8_t)(flags);                                  \
        (plain)[3]  = (uint8_t)(pct);                                    \
        (plain)[4]  = (uint8_t)((mv) >> 8);                              \
        (plain)[5]  = (uint8_t)(mv);                                     \
        (plain)[6]  = (uint8_t)(id)[0];                                  \
        (plain)[7]  = (uint8_t)(id)[1];                                  \
        (plain)[8]  = (uint8_t)(id)[2];                                  \
        (plain)[9]  = (uint8_t)(id)[3];                                  \
        (plain)[10] = (uint8_t)'V';                                      \
        (plain)[11] = (uint8_t)'S';                                      \
        (plain)[12] = (uint8_t)(d12);                                    \
        (plain)[13] = (uint8_t)(d13);                                    \
        (plain)[14] = (uint8_t)((uint32_t)(ctr) >> 16);                  \
        (plain)[15] = (uint8_t)((uint32_t)(ctr) >> 24);                  \
    } while (0)

#endif /* UPLINK_PLAIN_H */
