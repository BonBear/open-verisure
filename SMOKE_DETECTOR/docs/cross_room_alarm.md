# Design note: "in another room" alarms through the gateway

Status: proposal, nothing implemented. Written 2026-11-30 after the `IC6` sound table was
decoded ([re_worksheet.md](re_worksheet.md) section 4).

## Idea

The stock sound table has prompts for a fire that is somewhere else: sound 2 ("Warning! Smoke
alarm!" + "in another room"), sounds 4/7 ("Check smoke detector" + "in another room") and sound
14 (the suffix alone). The stock system therefore lets one detector announce another detector's
alarm. With our gateway the same can work across all OpenVerisure devices:

1. Detector A detects smoke and sends its alarm packet (flag bit 0, already in the protocol).
2. The gateway sees the alarm and sends a wake + command to every other detector.
3. Detectors B, C, ... play sound 2 in the configured language (`81 02 <lang>`), repeating while
   A is in alarm.
4. Home Assistant can trigger the same path: for example sound 9 ("Warning! Gas alarm! Leave the
   building!") from a gas sensor, or sound 1 from any other fire sensor.

## The problem: our detector cannot receive yet

The OpenVerisure smoke firmware only transmits (heartbeat and events). A detector must be woken
within seconds, but its battery budget is small: EM2 is ~1.6 µA and one `CR-2/3AZ` must last
years. Listening continuously (EFR32 RX, roughly 10 mA) is impossible.

## Proposed design: reuse the siren's wake-on-radio pattern

The siren already solves this (bench-verified 2026-11-25, see `.agents/memory/siren.md`
`SIREN/WOR_FAST_WAKE`):

- **Wake channel 869.525 MHz** (band 54, 10 % duty cycle), not 868.950 MHz (band 50, much
  tighter duty cycle that the gateway already budgets).
- The gateway sends a burst of short **wake packets** (per-device address + tag) that is longer
  than the device's sniff interval.
- A wake packet never carries the command itself. The device answers with a normal
  **authenticated poll on 868.950 MHz**, and the gateway puts the command into the downlink
  answer, as for the camera. The AES key, the counter and the replay filter stay as they are.

For the smoke detector:

| Part | Proposal |
| :--- | :--- |
| Sniff | EFR32 RX on 869.525 MHz for ~1-2 ms (RAIL, preamble/sync detect), every 1 s from the RTCC. A sniff could share the wake that the 4 s `PB11` chamber trigger already causes, but 4 s is a slow reaction for an alarm. |
| Budget | ~2 ms × ~10 mA every 1 s ≈ 20 µA if the sniff costs the full RX current; the real number depends on the RX start-up time and must be measured on the Otii. That is ~10× the EM2 floor, so make it a per-device option, as on the siren (the siren's WOR adds +13.8 µA). |
| Wake burst | Gateway: wake packets for > 1 s on 869.525 MHz, interleaved with 868.950 MHz RX slices (already done for the siren in `radio_task.cpp`). |
| Command | Downlink in the poll answer: play sound `a` in language `b`, repeat count, stop. Answers are authenticated like the camera's downlink. |
| Repeat | While detector A stays in alarm the gateway re-sends the command every ~10-20 s; "stop" when A clears or the user silences it in Home Assistant. |
| Language | One gateway setting (default 0x01 Swedish if `b` is confirmed as the language byte). |

## Gateway side

- New rule in the alarm handling: smoke alarm from one detector -> wake + play to all other
  detectors (and the siren, which can already play its own tones).
- Home Assistant: a `select`/`button` per detector or one "announce" service with sound number,
  for the gas alarm and test use.
- Duty cycle: the wake bursts count towards the band 54 budget (`duty_cycle.cpp`); an alarm
  burst every 10-20 s is well inside 10 %.

## Open questions before any code

1. Bench: confirm that `b` in `81 a b` selects the language (`-DSOUND_SWEEP` build).
2. Find how `IC301` reports smoke to the EFR32 (spray test, `-DPB11_TEST`): the alarm packet in
   step 1 depends on it.
3. Measure the EFR32 RX sniff cost on the Otii (start-up time and current at 869.525 MHz).
4. Optional: measure the stock reference unit (`3EA8VKXK`) on the Otii for periodic RX windows.
   The stock system plays "in another room", so it must listen somehow; its interval shows what
   Verisure found acceptable for battery life.
5. Decide whether the gateway or Home Assistant owns the "alarm elsewhere" rule (gateway: works
   without HA; HA: more flexible).
