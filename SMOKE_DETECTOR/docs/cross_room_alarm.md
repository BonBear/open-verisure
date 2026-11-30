# Design note: "in another room" alarms through the gateway

Status: **implemented and bench-verified (2026-11-30)** on `3EA8W6D6` + `868Receiver` gateway (two-way WOR, encrypted downlink `PLAY`/`STOP`/`fast_wake`, non-blocking playback, MQTT/HA, and gateway-autonomous cross-room alarm). Automatic smoke detection (`IC301 -> EFR32` alarm trigger) remains waiting on smoke test spray. Written 2026-11-30 after the `IC6` sound table was
decoded ([re_worksheet.md](re_worksheet.md) section 4).

## Idea

The stock sound table has prompts for a fire that is somewhere else: sound 2 ("Warning! Smoke
alarm!" + "in another room"), sounds 4/7 ("Check smoke detector" + "in another room") and sound
14 (the suffix alone). The stock system therefore lets one detector announce another detector's
alarm. With our gateway the same can work across all OpenVerisure devices:

1. Detector A detects smoke and sends its alarm packet (flag bit 0, already in the protocol).
2. The gateway sees the alarm and sends a wake + command to every other detector.
3. Detectors B, C, ... play sound 2 (`81 02 01`, Swedish `"Varning! Brand! i annat rum"` bench-confirmed on `3EA8W6D6`), repeating while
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
| Command | Downlink in the poll answer: play sound `a` (plus `b` parameter), repeat count, stop. Answers are authenticated like the camera's downlink. |
| Repeat | While detector A stays in alarm the gateway re-sends the command every ~10-20 s; "stop" when A clears or the user silences it in Home Assistant. |
| Language | Bench sweep (2026-11-30) showed `b = 0x00..0x0F` in `81 a b` does **not** switch language or volume (`3EA8W6D6` played Swedish on all steps); changing language from the detector's existing `IC301` setting requires finding a separate UART command (not needed if the detector already speaks the desired language). |

## Gateway side

- New rule in the alarm handling: smoke alarm from one detector -> wake + play to all other
  detectors (and the siren, which can already play its own tones).
- Home Assistant: a `select`/`button` per detector or one "announce" service with sound number,
  for the gas alarm and test use.
- Duty cycle: the wake bursts count towards the band 54 budget (`duty_cycle.cpp`); an alarm
  burst every 10-20 s is well inside 10 %.

## Open questions before any code

1. *(Resolved 2026-11-30)* Bench `-DSOUND_SWEEP` on `3EA8W6D6`: sounds 1–14 played cleanly in Swedish (`0x0E` = `"i annat rum"`), but `b = 0..15` in `81 01 b` changed neither language nor volume. Language selection (if needed) is a separate, still-unknown `IC301` command or persisted state.
2. Find how `IC301` reports smoke to the EFR32 (spray test, `-DPB11_TEST`): the alarm packet in
   step 1 depends on it.
3. Measure the EFR32 RX sniff cost on the Otii (start-up time and current at 869.525 MHz).
4. Optional: measure the stock reference unit (`3EA8VKXK`) on the Otii for periodic RX windows.
   The stock system plays "in another room", so it must listen somehow; its interval shows what
   Verisure found acceptable for battery life.
5. Decide whether the gateway or Home Assistant owns the "alarm elsewhere" rule (gateway: works
   without HA; HA: more flexible).

---

## Hardware & Protocol Specification: 869.525 MHz WOR RX Sniff

### 1. Wake Packet RF Parameters & Channel Switching (`rail_config.c`)

#### On-air parameters (matching gateway WOR TX in `868Receiver/src/radio_task.cpp`)

The gateway transmits WOR wake slices on `s_mod[0]` using the same base modem settings as `868.950 MHz`, overriding frequency, sync word, length, CRC, and `MCSM1`:

| Parameter | Gateway WOR (`868Receiver/src/radio_task.cpp`) | GW-SD3 `868.950 MHz` TX (`openverisure_868.radioconf`) | Action for `869.525 MHz` RX |
| :--- | :--- | :--- | :--- |
| Frequency | `FREQ = 0x21717A` (`CHANNR=0`) -> **`869.524963 MHz`** (Band 54, 10 % duty cycle) | `868.950 MHz` (`ch 0`), `bench_sweep` `868.750..869.150 MHz` (`ch 1..33`) | Add channel entry at **`869525000 Hz`** |
| Modulation / Shaping | 2-FSK, no Manchester, no whitening, MSB first | 2-FSK (`modulation_type=0`, `shaping_filter=0`), no whitening, MSB first (`frame_bitendian=1`) | **Unchanged** |
| Bitrate | `MDMCFG4=0x8A, MDMCFG3=0x83` -> **`38.383 kbps`** | `38400 bps` (`rail_config.c`: `38406 bps`, `+0.06 %` match) | **Unchanged** |
| Deviation | `DEVIATN=0x35` (`20.63 kHz` exact @ 26 MHz XOSC; codebase comment `21.4 kHz`) | `21400 Hz` (bench-verified on `868.950 MHz`) | **Unchanged** |
| Preamble | `MDMCFG1=0x22` -> **32 bits `0xAA`** | `32 bits` (`0xAA`, `preamble_pattern=2`) | **Unchanged** |
| Sync word | `SYNC1=0x2D, SYNC0=0xD4`, `MDMCFG2=0x03` (`30/32` sends word twice) -> **`0x2DD42DD4`** MSB-first | `0xD391D391` (`0x89CB89CB` in `rail_config.c`) | Switch via `RAIL_ConfigSyncWords()` (**see bit-order note below**) |
| Frame length | `PKTLEN=6`, `PKTCTRL0=0x04` (CRC-16 enabled) -> **8 bytes** after sync | Fixed **26 bytes** (`24 + 2`), RAIL CRC disabled | `RAIL_SetFixedLength(s_rail, 8)` for RX; restore `26` (`PKT_AIR_LEN`) for TX |
| CRC-16 | CC1101 hardware CRC-16 (`0x8005`, init `0xFFFF`, MSB-first) | Software `pkt_crc16()` (`packet.c`), same poly/init | Validate bytes `[0..5]` in software with `pkt_crc16()`, no RAIL HW CRC change |

#### Wake packet payload format (8 bytes after sync)

Identical to `SIREN/firmware/src/cc1101.c` (`cc1101_wor_read`) and `868Receiver/src/radio_task.cpp` (`wakeBuildPacket`):

- `[0]` `addr8`: 8-bit FNV-1a hash of the 8-character `DEVICE_ID` (`radioWorIdHash()` in `868Receiver/src/radio_task.h` / `SIREN/firmware/src/cc1101.h`: `h = 2166136261`, `h ^= c`, `h *= 16777619`, `a = (h ^ (h >> 8)) & 0xFF`, `if (a == 0 || a == 0xFF) a ^= 0x5A`).
- `[1..2]` `0x57, 0x4F` (`'W'`, `'O'`).
- `[3..4]` `tag16`: `(uint16_t)(h >> 16)`, big-endian (`tag16 >> 8`, `tag16 & 0xFF`).
- `[5]` `rxInMs`: milliseconds to wait after wake RX before transmitting the `868.950 MHz` poll so it lands in `s_mod[0]`'s `868.950 MHz` RX slice (siren clamps to `<= 200 ms`, `CC_WOR_MAX_RX_MS`).
- `[6..7]` Big-endian CC1101 CRC-16 over `[0..5]`.

#### Gateway burst cadence vs. sniff interval

- `16` total on-air bytes (`128` bits) = **`3.335 ms`** per packet (`DUTY_AIRTIME_WAKE6_US = 3335`).
- Each **`74 ms` slice** (`WAKE_SLICE_MS = 74`) sends **`14` back-to-back packets** (`46.69 ms` continuous TX via `MCSM1=0x32`), followed by a **`~27.3 ms` gap** (`~2.8 ms` SPI/reconfig + `~24.5 ms` RX on `868.950 MHz`, extendable if a frame arrives).
- Default burst (`WAKE_MAX_SLICES = 28`) lasts **`2,072 ms`** (`~1.31 s` TX airtime; `dutyCycleAllowGwWake()` enforces Band 54 `360 s/h` limit with `1.6 s` headroom).
- **Phase-alignment constraint:**
  - At **`1.000 s`** sniff period: `1000 mod 74 = 38 ms`. Because the `46.7 ms` TX phase exceeds `38 ms` (and the gap is `27.3 ms < 38 ms`), **two sniffs `1.000 s` apart cannot both fall inside the `27.3 ms` RX gap** across the `2,072 ms` burst (as long as the sniff window is `>= ~3.8–4.0 ms`, see section 2).
  - At **`2.000 s`** sniff period: `2000 mod 74 = 2 ms`, and `2,072 ms` allows only **1** sniff in most bursts -> ~`37 %` single-shot miss rate in the `27.3 ms` gap unless gateway `WAKE_MAX_SLICES` is extended (e.g. `>= 42` slices / `~3.1 s` for `2 s` devices, or `>= 60` slices / `~4.4 s` for `4 s` devices).

#### Single vs. second channel config in `rail_config.c`

Use a **single `RAIL_ChannelConfig_t` (`channelConfigs[0]`)** with an added `RAIL_ChannelConfigEntry_t` for `869525000 Hz` (e.g., `<channel_config_entry name="ch869525">` in `openverisure_868.radioconf`, channel `34` to preserve `ch 0` TX and `ch 1..33` CW sweep, regenerated with `Efr32RadioConfiguratorUcAdapter.py` for family `nixi`):

- `869.525 MHz` is only **`+575 kHz`** above `868.950 MHz`; the existing `OpenVerisure_channels` already spans `400 kHz` (`868.750..869.150 MHz`) with `.phyConfigDeltaAdd = NULL`. Regenerating via the configurator confirms whether `.phyConfigDeltaAdd` stays `NULL` (expected) and gives `ch869525` its own `RAIL_ChannelConfigEntryAttr_t`.
- Avoid two separate `RAIL_ChannelConfig_t` configs + `RAIL_ConfigChannels()`: `RAIL_ConfigChannels()` reloads the full `OpenVerisure_modemConfigBase` register array and resets custom sync words (`rail.h` line 799). Switching between `ch 0` TX and `ch 34` RX inside one `RAIL_ChannelConfig_t` only passes the channel index to `RAIL_StartTx()` / `RAIL_StartRx()` (plus `RAIL_SetFixedLength` and `RAIL_ConfigSyncWords` while `RAIL_Idle`).

#### Critical RAIL sync-word & camera-coexistence details

1. **LSB-first bit order (`RAIL_SyncWordConfig_t`, `rail_types.h` line 3497):** `syncWord1`/`syncWord2` are transmitted/received **LSB first** on air. Confirmed in `rail_config.c` line 174: MSB-first `0xD391D391` is encoded as `0x89CB89CB` (`bitrev8(0xD3)=0xCB`, `bitrev8(0x91)=0x89`). Applying the same transform to `0x2DD42DD4` gives **`0x2BB42BB4`** (`bitrev8(0x2D)=0xB4`, `bitrev8(0xD4)=0x2B`). Verify against `RAIL_GetSyncWords()` and live gateway TX on the bench.
2. **Do not enable `0xD391D391` during `869.525 MHz` sniffs:** Cameras send 56-byte picture chunks on `869.525 MHz` (`DL_PCH_CH_869525 = 0` in `downlink.h`) with sync `0xD391D391`. Even though `RAIL_SUPPORTS_DUAL_SYNC_WORDS == 1` on xG14, keep only `0x2BB42BB4` active during WOR RX (`syncWord1 = syncWord2 = 0x2BB42BB4`, or verify whether `syncWord2 = 0` disables `SYNC2`), and switch back to `0x89CB89CB` (plus `RAIL_SetFixedLength(..., 26)`) before `868.950 MHz` TX/downlink.
3. **Hardware address filter (optional):** `RAIL_ConfigAddressFilter()` (`offset=0, size=1` on `addr8`) can abort non-matching wake packets after byte 0 (`~1.46 ms` earlier), but adds mode-toggle overhead (must disable before `868.950` RX). Software validation after the 8-byte RX is simpler for initial bring-up.

---

### 2. EFR32FG14 RAIL RX-Sniff Sequence from EM2 & Critical Caveats

#### Sequence from EM2 (`power.c`, `radio.c`, `em_emu.c`)

1. **RTCC wake:** `power_sleep_until()` sleeps in `EMU_EnterEM2(true)` with `RAIL_SLEEP_CONFIG_TIMERSYNC_DISABLED` (`WAKE_CH = 1` at `1024 Hz` LFXO — `1 s` = `1024` ticks, `2 s` = `2048` ticks, `4 s` = `4096` ticks exact; note `TIMERSYNC_DISABLED` avoids colliding with `RAIL_TIMER_SYNC_RTCC_CHANNEL_DEFAULT = 1U` in `rail_chip_specific.h`).
2. **HFXO startup (`em_emu.c` lines 480–517):** `EMU_EnterEM2(true)` wakes on `HFRCO`, re-enables `HFXO`, and calls `CMU_CLOCK_SELECT_SET(HF, HFXO)`, blocking until `CMU_STATUS_HFXORDY`. Because `clocks_init()` (`main.c`) already completed first-time auto Peak-Detect/Shunt calibration and placed `HFXOCTRL` in `CMD` mode (`em_cmu.c` line 11316), subsequent EM2 wakes only wait for physical crystal ramp + `CMU_HFXOINIT_DEFAULT` timeouts (`startupTimeout = 4K` cycles = `106.7 us`, `steadyTimeout = 256` cycles = `6.7 us` at `38.4 MHz`).
3. **RAIL wake & RF setup:** Call `radio_wake(elapsed_us)`. If the last radio op was `868.950 MHz` TX, ensure `RAIL_Idle`, `RAIL_SetFixedLength(s_rail, 8)`, and `RAIL_ConfigSyncWords(s_rail, &wor_sync)` (these persist across `RAIL_Sleep`/`RAIL_Wake` as long as no `868.950` TX ran).
4. **RX sniff window (two RAIL v2 options — evaluate both on bench):**
   - **Option A — Fixed search timeout (`RAIL_SetStateTiming` / `RAIL_ScheduleRx`):**
     - Configure `RAIL_SetRxTransitions(s_rail, &(RAIL_StateTransitions_t){ RAIL_RF_STATE_IDLE, RAIL_RF_STATE_IDLE })`.
     - Either `RAIL_SetStateTiming` with `rxSearchTimeout = 4000` us + `RAIL_StartRx(s_rail, RX_CH, NULL)` (aborts on `RAIL_EVENT_RX_TIMEOUT`), or `RAIL_ScheduleRx()` (`startMode = RAIL_TIME_DISABLED`, `end = 4000`, `endMode = RAIL_TIME_DELAY`, `rxTransitionEndSchedule = 0`, `hardWindowEnd = 0` so an in-progress packet finishes cleanly before `RAIL_EVENT_RX_SCHEDULED_RX_END`).
     - Wait in **`EMU_EnterEM1()`** (HF clock must stay running for RAIL!) until packet completion or timeout, then `RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true)`.
     - **Why `~3.8–4.0 ms` minimum for a fixed window:** Since packets inside a slice are back-to-back (`3.335 ms` each, `2.08 ms` payload+CRC + `0.83 ms` preamble + `0.83 ms` sync), opening RX just after packet `k`'s sync requires waiting up to `~3.75 ms` to finish packet `k+1`'s sync word (`1–2 ms` fixed window would miss whenever RX starts mid-payload).
   - **Option B — Early-exit `MULTI_SENSE` (`RAIL_ConfigRxDutyCycle`, `rail.h` line 5608):**
     - `EFR32FG14` (`_SILICON_LABS_32B_SERIES_1_CONFIG == 4`) defines `RAIL_SUPPORTS_CHANNEL_HOPPING == 1` (`rail_features.h` line 161; verify runtime `RAIL_SupportsChannelHopping(s_rail)`).
     - Configure `RAIL_RX_CHANNEL_HOPPING_MODE_MULTI_SENSE` (or `_WITH_OPTIONS` + `RSSI_THRESHOLD`) using `RAIL_RxChannelHoppingConfigMultiMode_t`:
       - `timingSense`: `~600 us` (`openverisure_868.radioconf` uses `symbols_in_timing_window = 14` = `365 us` at `38.4 kbps` + AGC settle).
       - `preambleSense`: `~1200–1400 us` (allows reaching preamble if timing was sensed mid-payload).
       - `syncDetect`: `~4000 us` (max wait to capture `0x2DD42DD4` if FSK symbols were detected).
     - On an empty channel (`>99.99 %` of sniffs), `DEMOD_TIMING_SENSED` never stays asserted -> RX ends in **`~0.6–0.8 ms`** with `RAIL_EVENT_RX_DUTY_CYCLE_RX_END`; callback calls `RAIL_Idle(s_rail, RAIL_IDLE_ABORT, true)`. During a gateway burst, modulated FSK data asserts `DEMOD_TIMING_SENSED` even mid-payload, extending to `syncDetect` (`4.0 ms`) to catch the next packet.
     - *Note:* RAIL duty-cycling does **not** automatically enter EM2; the app must still `RAIL_Idle()` on `RAIL_EVENT_RX_DUTY_CYCLE_RX_END` and re-enter `power_sleep_until()` (per SDK example, `rail.h` line 5555). Reinitialize the `MultiMode` struct before `RAIL_ConfigRxDutyCycle()` (`rail_types.h` line 4996).
5. **On wake packet match:** Validate `pkt_crc16(buf, 6) == crc_be && buf[0] == s_wor_addr && buf[1] == 'W' && buf[2] == 'O' && tag == s_wor_tag`, clamp `rx_in_ms <= 200`, switch back to `ch 0` (`868.950 MHz`), `0x89CB89CB`, length `26`, wait `rx_in_ms` (EM2/EM1), then run the authenticated `868.950 MHz` poll + downlink RX sequence.
6. **Return to EM2:** Ensure radio is `RAIL_IDLE`, call `RAIL_Sleep(0, &allowed)` inside `power_sleep_until()`, and check `g_sleep_refused == 0`.

#### Critical Hardware & Firmware Caveats

- **DC-DC vs. bypass:** On GW-SD3, `DVDD`, `RFVDD`, and the TX balun share the `1.8 V` DC-DC (`EMU_DCDCInit` -> `emuDcdcModeEM23_LowPower`). Keep DC-DC active (`dcdc_policy()` only switches to bypass `< 2500 mV`, and production `RESETn` supervisor resets `< ~2.65 V`). Switching `EMU_DCDCModeSet()` must remain EM0 + radio IDLE only (`main.c`).
- **RFVDD / Synth warm-up:** `RAIL_ConfigCal(RAIL_CAL_ALL)` handles VCO temp recalibration automatically on `RXWARM`. Evaluate `RAIL_EnableCacheSynthCal(s_rail, true)` (`rail.h` line 2567; 2-entry cache matches our exact 2 channels `ch 0` + `ch 34`) to avoid VCO cal overhead on every periodic sniff.
- **No PA/LNA/FEM pins:** `SUBGRF_OP/ON` and `SUBGRF_IP/IN` feed passive discrete matching (`LMID`/`LGATE`) and the passive `341 ZF` SAW bandpass filter to the wire antenna; no external PA/LNA GPIOs exist.
- **AVDD ADC wake droop:** `battery_read_mv()` reads `40–120 mV` low within `~1 ms` of EM2 wake. Keep battery reads strictly after TX (`send_packet()`), never right after an RX sniff.
- **WDOG0 & `PB11` schedule sharing:** `WDOG0` (`WDOG_FEED_MS = 60 s`) gets fed on every sniff wake (`<= 4 s`), eliminating separate 60 s feed wakes. Merge `next_sniff` into the `policy_earlier()` loop alongside `PB11` (`4 s`) so a `1 s`/`2 s`/`4 s` sniff shares the `4 s` `PB11` HFXO wake instead of waking twice.
- **Anti-DoS protection:** Mirror `SIREN` (`wor_record_empty_wake`): apply a short cooldown after an answered wake (`WOR_COOLDOWN_CMD_S`) and exponential pause/backoff if valid WOR bursts repeatedly fail to produce an authenticated gateway downlink command.

---

### 3. Power Budget Estimate (`3.0 V` CR-2/3AZ, DC-DC `1.8 V`)

**Confirmed bench values (`SMOKE_DETECTOR/firmware/README.md`, `3EA8W6D6` @ `3.0 V`):**
- EM2 floor (probes detached): **`1.6 µA`**
- EM2 mean between packets (includes `~0.27 mA / 3.5 ms` DC-DC LP refresh pulse pairs every `~360 ms`): **`2.9 µA`**
- EM0 CPU active (HFXO `38.4 MHz`, radio idle): **`~4.8 mA`**

**Estimated per-sniff components (EFR32FG14 typical @ `3.0 V` -> `1.8 V` DC-DC; *must be measured on Otii*):**
- EM2->EM0 HFXO startup + RAIL wake/state setup (`~0.35–0.50 ms` @ `~3–5 mA` avg): **`~1.5–2.5 µC`**
- `RXWARM` / synth lock (`~0.10–0.25 ms`, lower if `RAIL_EnableCacheSynthCal` works): **`~1.0–2.0 µC`**
- Active RX (`RXSEARCH`) battery draw (`I_rx`): **`~7–10 mA`** (estimated from EFR32FG14 Sub-GHz RX at `1.8 V` via ~85–90 % DC-DC vs. `10 mA` conservative budget above)
  - **Option A (Fixed `4.0 ms` window):** `4.0 ms × 7–10 mA = 28–40 µC` -> **`~30–45 µC / sniff`**
  - **Option B (`MULTI_SENSE` / RSSI-gate `0.6–0.8 ms` empty exit):** `0.6–0.8 ms × 7–10 mA = 4.2–8.0 µC` -> **`~7–12.5 µC / sniff`**

Using the **`2.9 µA`** EM2 mean (which already includes DC-DC refresh pulses; `1 µA = 8.766 mAh/yr`):

| Sniff mode | Per-sniff charge *(est.)* | 1 s interval | 2 s interval | 4 s interval |
| :--- | :--- | :--- | :--- | :--- |
| **Fixed `4.0 ms`** (Option A) | `30–45 µC` | `+30.0–45.0 µA` -> **`32.9–47.9 µA`** (`288–420 mAh/yr`) | `+15.0–22.5 µA` -> **`17.9–25.4 µA`** (`157–223 mAh/yr`) | `+7.5–11.3 µA` -> **`10.4–14.2 µA`** (`91–124 mAh/yr`) |
| **`MULTI_SENSE` `0.6–0.8 ms`** (Option B) | `7–12.5 µC` | `+7.0–12.5 µA` -> **`9.9–15.4 µA`** (`87–135 mAh/yr`) | `+3.5–6.3 µA` -> **`6.4–9.2 µA`** (`56–81 mAh/yr`) | `+1.8–3.1 µA` -> **`4.7–6.0 µA`** (`41–53 mAh/yr`) |
| *Siren CC1101 WOR reference* | *`~13.8 µC` measured* | *`+13.8 µA` WOR overhead (`~21.4 µA` total)* | — | — |

*(If `MULTI_SENSE` achieves `< ~12 µC/sniff`, a **`1 s`** or **`2 s`** EFR32 sniff stays near `~10–15 µA` / `~6.5–9 µA` total — roughly `3–5×` the `2.9 µA` EM2 floor with ~1 s alarm response. If only fixed `4 ms` is reliable, `2 s` or `4 s` with an extended gateway burst keeps total draw `< ~14–25 µA`.)*

---

### 4. Minimal Otii Bench-Test Plan (`-DRX_SNIFF_BENCH` on `3EA8W6D6`)

Build a new variant in `SMOKE_DETECTOR/firmware/Makefile` (`-DRX_SNIFF_BENCH`, `3.0 V` / `0.5 A` Otii supply; **disconnect Saleae clips and SWD cable during current captures**, wait `> 10 s` past `DEBUG_WINDOW_MS` + `LFXO` settle):

1. **Phase 1 — Wake + HFXO charge baseline (no RX, `1 s` RTCC wake):**
   - Sub-mode waking every `1024` ticks (`1 s`), calling `radio_wake()` (no `RAIL_StartRx`, no TX, no `PB11`, no `CP92`), returning immediately to `EMU_EnterEM2(true)`.
   - **Measure:** per-wake charge (`µC`) and HFXO lock duration (`µs`) on Otii; confirm `g_sleep_refused == 0` over SWD (`connect_mode=attach`).
2. **Phase 2 — Empty-channel RX sniff cost (`869.525 MHz`, `1 s` RTCC wake):**
   - Run 60 s captures for:
     - **2a:** Fixed `rxSearchTimeout = 4000 µs` (`RAIL_StartRx` on `ch 34`).
     - **2b:** `RAIL_ConfigRxDutyCycle(MULTI_SENSE)` (`timingSense=600 µs`, `preambleSense=1300 µs`, `syncDetect=4000 µs`), testing with and without `RAIL_EnableCacheSynthCal(true)` and `RSSI_THRESHOLD`.
   - **Measure:** true `Q_sniff` (`µC/wake`), `RXWARM` + `RXSEARCH` duration/current (`mA`), EM2 floor between sniffs (`~1.6 µA` / `~2.9 µA` mean), and `g_sleep_refused == 0`. Pick sniff interval from measured `Q_sniff`.
3. **Phase 3 — Live gateway wake & channel-switch round-trip:**
   - Trigger gateway `869.525 MHz` wake burst for `3EA8W6D6`'s `(addr8, tag16)` at bench distance (~1–3 m) and across a room.
   - **Verify via SWD (`connect_mode=attach`) + gateway log:** `g_sniff_sync`, `g_sniff_rx_ok`, `g_sniff_crc_err`, `g_sniff_rssi_last`, `g_sniff_rx_in_ms`, followed by `rxInMs` wait -> `868.950 MHz` poll TX (`0x89CB89CB`, len `26`) authenticated on gateway -> clean return to `869.525 MHz` sniff + `~2.9 µA` EM2 mean.
   - **Negative check:** send a wake burst for another ID (`2S5F554X`) and camera PCH chunks on `869.525 MHz` (`0xD391D391`) -> verify `0` false wakes.
4. **Phase 4 — Optional stock reference capture (`3EA8VKXK`):**
   - Otii capture on untouched `3EA8VKXK` (with `PB11` active after test hold) to observe Verisure's factory RX sniff interval/cost.

---

### 5. Spec Verification Checklist (Bench)

1. **On-air sync word encoding (`0x2BB42BB4`):** Confirm `RAIL_GetSyncWords()` layout and live CC1101 interoperability, plus whether `syncWord2 = 0` disables `SYNC2` cleanly or requires `syncWord2 = 0x2BB42BB4` so camera PCH packets (`0xD391D391`) on `869.525 MHz` never trigger `SYNC2`.
2. **`rail_config.c` regeneration at `869.525 MHz`:** Regenerate via `Efr32RadioConfiguratorUcAdapter.py` (`nixi`) to confirm `.phyConfigDeltaAdd` stays `NULL` at `+575 kHz`, and measure `341 ZF` SAW filter loss / RSSI on `3EA8W6D6` at `869.525 MHz`.
3. **True `Q_sniff` & `MULTI_SENSE` reliability on EFR32FG14:** Verify `RAIL_SupportsChannelHopping(s_rail)` at runtime, test `RAIL_EnableCacheSynthCal(true)`, measure real `µC/sniff` on Otii (`3.0 V` and `2.7 V`), and verify `MULTI_SENSE` catches mid-payload entries reliably without `g_sleep_refused > 0` (also check RSSI threshold calibration before enabling `OPTION_RSSI_THRESHOLD`).
4. **Sniff period vs. `WAKE_BURST_MS` (`2,072 ms`):** If Otii forces a `2 s` or `4 s` sniff interval, gateway `WAKE_MAX_SLICES` (`868Receiver/src/radio_task.cpp`) must be extended beyond the chosen interval (and avoid `2000 mod 74 = 2 ms` gap lock-in).
5. **End-to-end cross-room alarm prerequisites (separate from RX sniff):** `868.950 MHz` poll/downlink RX window (`~120 ms` after poll TX, AES-128-ECB validation via `CRYPTO_AES_DecryptKey128()`), and `IC301 -> EFR32` smoke-alarm detection (`-DPB11_TEST` + smoke). *(Sound playback `81 01..0E 01` is bench-confirmed in Swedish; `IC301` language-switch command remains open if non-default languages are needed.)*

---

### 6. Bench Verification Results (`3EA8W6D6`, `3.0 V` Otii Arc, 2026-11-30)

1. **Otii Arc 4 kHz current measurements (`-DRX_SNIFF_BENCH`, `1.0 s` sniff period, `3.0 V`):**

| Mode | Mean (1 s) | EM2 floor (`p50`) | Charge / sniff | Empty exit |
| :--- | :---: | :---: | :---: | :---: |
| **Mode 0** — Wake + HFXO baseline (no RX) | `5.08 µA` | `1.57 µA` | `3.21 µC` | — |
| **Mode 3** — **RSSI-gated `-88 dBm` (`TIMEOUT_WITH_OPTIONS`, 4 ms max)** | **`10.12 µA`** | **`1.57 µA`** | **`9.92 µC`** | **`543 µs`** |
| **Mode 2** — `MULTI_SENSE` (`600 / 1300 / 4000 µs`) | `12.82 µA` | `1.51 µA` | `13.69 µC` | `798 µs` |
| **Mode 1** — Fixed `4 ms` RX search | `47.34 µA` | `1.29 µA` | `57.71 µC` | `4172 µs` |

2. **Key hardware findings:**
   - **Mode 3 (RSSI-gated `-88 dBm`) wins on both power and reliability:** `MULTI_SENSE` missed mid-payload entries because `TIMING_SENSED` expects alternating `0xAA` preamble bits, whereas RSSI-gating triggers on any carrier (preamble, sync, or mid-payload) while exiting in `543 µs` on an empty channel (`~10.1 µA` mean at `1 s` -> `~89 mAh/yr` on `CR-2/3AZ`).
   - **`RAIL_EnableCacheSynthCal()`** is not supported on EFR32FG14 (`g_wor_cache_ok = 0`).
   - **Off-harmonic sniff period (`935..966 ms` LFSR jitter):** fixed `1000.0 ms` phase-locks to the gateway's `~76.9 ms` wake slice (`1000 / 13 = 76.92 ms`); jittered `935..966 ms` gave `4/4` (100 %) live WOR catches (`g_wor_empty = 0`).
   - **EFR32 `CRYPTO_AES_ECB128(..., false)`** requires the expanded decryption key from `CRYPTO_AES_DecryptKey128()`, not the raw encryption key.
   - **ACK-flush gap:** a `30 ms` EM2 pause before the immediate follow-up `0x5C` ACK poll lets `CC1101#1` return from TX to RX cleanly (`+56 ms` round-trip).
3. **Live E2E (`3EA8W6D6` <-> `COM9` gateway, speaker unplugged):** `12/12` encrypted downlinks (`g_dl_ok = 12`), `4/4` WOR wakes (`g_wor_empty = 0`), `g_sleep_refused = 0`, battery steady at `3009–3010 mV`, verified boot `fast_wake=ON`, `PLAY` (sound 11 2x + sound 2 10x), mid-playback `STOP`, and `fast_wake=OFF`.
