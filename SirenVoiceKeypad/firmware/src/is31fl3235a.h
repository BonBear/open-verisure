/*
 * 2x IS31FL3235A 28-channel LED driver (I2C0 LOC28, PF4/PF5, 7-bit 0x3C & 0x3F).
 *
 * Verified register map (captured 2026-12-03, 2,230 ACKs, 0 NACKs):
 *   0x00       Shutdown (0x00 = software shutdown, 0x01 = normal operation)
 *   0x05..0x20 PWM registers for OUT1..OUT28
 *   0x25       PWM Update latch (write 0x00)
 *   0x2A..0x45 LED Control for OUT1..OUT28 (bit 0 = enable, bits 2:1 = current divider)
 *   0x4A       Global Control (0x00 = normal, 0x01 = shutdown all LEDs)
 *   0x4B       Output Frequency (0x00 = 3 kHz, 0x01 = 22 kHz)
 *   0x4F       Reset all registers (write 0x00)
 *
 * NOTE: Hardware SDB (pin 29, shared between both chips) must be HIGH for I2C ACKs.
 */
#ifndef SVK_IS31FL3235A_H
#define SVK_IS31FL3235A_H

#include <stdbool.h>
#include <stdint.h>

#define IS31_REG_SHUTDOWN   0x00u
#define IS31_REG_PWM_BASE   0x05u  /* OUT1 = 0x05 .. OUT28 = 0x20 */
#define IS31_REG_UPDATE     0x25u
#define IS31_REG_CTRL_BASE  0x2Au  /* OUT1 = 0x2A .. OUT28 = 0x45 */
#define IS31_REG_GLOBAL     0x4Au
#define IS31_REG_FREQ       0x4Bu
#define IS31_REG_RESET      0x4Fu
#define IS31_NUM_CHANNELS   28u

bool is31_init(void);
void is31_set_sdb(bool enable);
void is31_set_rail(bool enable);
bool is31_set_pwm(uint8_t addr7, uint8_t out_1_to_28, uint8_t pwm);
bool is31_update(uint8_t addr7);
bool is31_shutdown(uint8_t addr7, bool enable_normal);
bool is31_reset(uint8_t addr7);

#endif /* SVK_IS31FL3235A_H */
