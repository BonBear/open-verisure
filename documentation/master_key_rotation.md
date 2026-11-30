# Master key rotation

How to replace the gateway master key and re-key every device. Every device key is derived from
the master key (`Device_Key = AES-128_ECB(Master_Key, Pad16(Device_ID))`, see
[cryptography_and_protocol.md](cryptography_and_protocol.md)). A new master key therefore means a
new key on the gateway and a reflash of every device that talks to it.

Rotate the key when it may have leaked (for example after it was committed or published) and
before a real deployment.

## Rules

- The key exists only in the git-ignored `868Receiver/src/secrets.h`, the gateway's NVS, and the
  generated, git-ignored `config.h` files. Never paste it into a chat, an issue, a commit or a log.
- Compare keys by their **check value** (KCV: the first 3 bytes of `AES(key, 16 zero bytes)`).
  `derive_key.py`, `cc1110_tools.py`, the camera flash script and the gateway `status` command
  print only the check value.
- `derive_key.py --generate-master` prints the new key once. Run it in your own terminal, copy
  the key into `secrets.h`, then clear the terminal.

## 0. Before you start

- [ ] The gateway is online (USB serial or web portal) and every device you want to keep is at
      hand with its flasher.
- [ ] Note the current check value in the gateway's `status` output.
- [ ] Note each device's ID from its label. The bench devices are listed in step 3.

## 1. Generate the new key

```bash
python derive_key.py --generate-master
```

Put the key into `868Receiver/src/secrets.h` as `MASTER_KEY_HEX`. All the tools below read it from
there. Check its value without printing the key:

```bash
python derive_key.py --id 2JHL2KMX        # prints "Master Key : check value XXXXXX"
```

## 2. Switch the gateway

The gateway stores both `"master_key"` and `"compiled_key"` in NVS (`868Receiver/src/config_manager.cpp`).
Recompiling and flashing with a **new `MASTER_KEY_HEX` in `secrets.h`** automatically detects the
change against `"compiled_key"` and overwrites the NVS key on boot. You can also switch the key
without reflashing:

- **Rebuild & flash with new `secrets.h`:** automatically updates the NVS master key on first boot
  while keeping Wi-Fi, MQTT, portal password, and replay counters.
- **Serial CLI:** `setkey <32 hex characters>`, typed in your own terminal. It is stored in NVS
  at once.
- **Web portal:** the setup page's master key field.

Check that `status` shows the new check value. From now on every device that has not been
reflashed fails authentication: that is expected until step 4.

The gateway's replay state (the last counter per device ID, kept in the separate `"replay"` NVS
namespace) does not depend on the key and is preserved by `setkey`, the portal, reflashing, and
even CLI `reset` (which only clears the `"gateway"` NVS namespace). That means the counter seeding
in step 4 keeps working; if you ever need to forget one device's counter, use `replay reset <ID>`.

## 3. Regenerate the device configs

Each `config.h` holds the device ID and its derived key; `derive_key.py` reads the master key from
`secrets.h`.

| Device | ID (bench) | Config | Command |
| :--- | :--- | :--- | :--- |
| Door sensor | `2JHL2KMX` | `VerisureDoorSensor/config.h` | `python derive_key.py --id <ID> --write-config` |
| Camera (`MD_CAM`) | `2NCEKS3T` | `MD_CAM/firmware/config.h` | written by `MD_CAM/build_and_flash_md_cam.py` from `secrets.h` |
| Smoke detector | `3EA8W6D6` | `SMOKE_DETECTOR/firmware/src/config.h` | `python derive_key.py --id <ID> -w -o SMOKE_DETECTOR/firmware/src/config.h` |
| Siren | `2S5F554X` | `SIREN/firmware/include/config.h` | `python derive_key.py --id <ID> --out SIREN/firmware/include/config.h` |
| Smoke detector Unit 1 (parked) | `3EB7KFZQ` | as smoke detector | when it is repaired |

Stock devices with their original Verisure firmware (for example the reference smoke detector
`3EA8VKXK`) do not use our master key and are not affected.

## 4. Reflash every device

The counter must keep rising above the gateway's last accepted value, or the replay filter drops
the packets:

| Device | Flash | Counter after the reflash |
| :--- | :--- | :--- |
| Door sensor | `python VerisureDoorSensor/build_and_flash.py` | seeded from the gateway (`/api/replay?id=<ID>`), automatic |
| Camera | `python MD_CAM/build_and_flash_md_cam.py` | seeded from the gateway, automatic |
| Smoke detector | `make` + `py -3.12 tools/flash.py build/smoke.hex` (firmware README) | kept: the counter pages lie outside the image |
| Siren | `pio run -d SIREN/firmware` + the ESP32-C3 BSL flasher (`tools/esp32_msp430_bsl`) | rebuild with `-DCTR_SEED=<block>` if the flash step erased Info flash |

If a device's packets show up as failed authentication or replay after the reflash, check its
check value against the gateway's, then its counter (`replay` commands in the gateway CLI).

After each reflash, check that the gateway log shows the device's boot packet as
`AUTHENTICATED` (or that Home Assistant shows it online again).

## 5. Clean up

- [ ] Delete old build outputs that contain the old key as raw bytes (`build/` folders of
      `VerisureDoorSensor`, `MD_CAM/firmware`, `SMOKE_DETECTOR/firmware`, `SIREN/firmware/.pio`).
      They are git-ignored but stay on disk.
- [ ] Delete or rebuild local release packages and hex files made with the old key.
- [ ] Run `python .github/scripts/check_secrets.py` and confirm nothing is staged that holds a key.
- [ ] Update the check value noted in `.agents/handover.md` (only the check value).

## 6. The old key in git history

Once no device uses the old key, it only decrypts old recorded traffic. Whether to also rewrite
the git history (force-push, all clones invalid) is a separate decision; rotating the key is what
protects the devices.
