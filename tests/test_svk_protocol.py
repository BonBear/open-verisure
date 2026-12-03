"""Unit tests for GW-SVK Siren Voice Keypad protocols (MSP430 I2C CRC, Si4463 RF math, OpenVerisure framing)."""
import pytest


def msp430_crc16(data: bytes) -> int:
    """Low 16 bits of CRC-32/MPEG-2 (poly=0x04C11DB7, init=0xFFFFFFFF, xorout=0)."""
    crc = 0xFFFFFFFF
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF
            else:
                crc = (crc << 1) & 0xFFFFFFFF
    return crc & 0xFFFF


def msp430_verify(frame: bytes) -> bool:
    if len(frame) < 4:
        return False
    expected = int.from_bytes(frame[-2:], "little")
    return msp430_crc16(frame[:-2]) == expected


def cc1101_crc16(data: bytes) -> int:
    """CC1101 / OpenVerisure CRC-16 (poly=0x8005, init=0xFFFF, MSB-first)."""
    crc = 0xFFFF
    for b in data:
        for _ in range(8):
            if ((crc & 0x8000) >> 8) ^ (b & 0x80):
                crc = ((crc << 1) ^ 0x8005) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
            b = (b << 1) & 0xFF
    return crc


@pytest.mark.parametrize(
    "frame_hex",
    [
        # Captured boot & polling frames from GW-SVK unit 2F48 ZCN4 (2026-12-02)
        "01 01 16 B8",
        "05 02 01 00 1B 93",
        "02 02 FF FF D1 C8",
        "02 01 00 00 25 59",
        "02 01 40 00 69 35",
        "02 01 00 02 4B 62",
        "02 01 20 00 03 6F",
        "04 01 01 00 25 FC",
        "05 00 08 84",
        "18 02 00 00 DC 31",
        "18 02 00 01 6B 2C",
        "18 02 00 02 B2 0A",
        "18 02 00 03 05 17",
        "18 02 00 04 00 47",
    ],
)
def test_msp430_captured_frames_crc(frame_hex: str) -> None:
    frame = bytes.fromhex(frame_hex)
    assert msp430_verify(frame)
    # Flipping any bit must fail verification
    corrupted = bytearray(frame)
    corrupted[0] ^= 0x01
    assert not msp430_verify(bytes(corrupted))


def test_msp430_key_mask_decode() -> None:
    for frame_hex, expected_mask in [
        ("02 01 00 00 25 59", 0x0000),
        ("02 01 40 00 69 35", 0x0040),
        ("02 01 00 02 4B 62", 0x0200),
        ("02 01 20 00 03 6F", 0x0020),
    ]:
        frame = bytes.fromhex(frame_hex)
        assert msp430_verify(frame)
        assert frame[0] == 0x02 and frame[1] == 0x01
        mask = int.from_bytes(frame[2:4], "little")
        assert mask == expected_mask


def test_si4463_868_950_mhz_26mhz_xtal_math() -> None:
    f_xo = 26_000_000.0
    outdiv = 4
    npresc = 2
    k = npresc * f_xo / outdiv  # 13.0 MHz

    # 868.950 MHz: INTE=0x41 (65), FRAC=0x0EBD0C (965900)
    inte = 0x41
    frac = 0x0EBD0C
    assert (1 << 19) <= frac < (1 << 20)
    fc = (inte + frac / (1 << 19)) * k
    assert abs(fc - 868_950_000.0) < 20.0

    # Data rate: MODEM_DATA_RATE=384000, NCOMOD=26e6, OSR=10 -> 38400 bps
    data_rate_reg = 0x05DC00
    ncomod = 0x018CBA80
    osr = 10
    bitrate = data_rate_reg * f_xo / (ncomod * osr)
    assert bitrate == pytest.approx(38_400.0, rel=1e-6)

    # Frequency deviation: 0x00035F (863) -> 21.40 kHz
    freq_dev_reg = 0x00035F
    f_dev = freq_dev_reg * k / (1 << 19)
    assert abs(f_dev - 21_400.0) < 5.0

    # Si4463 SYNC_CONFIG (0x1100): [6:4] RX_ERRORS=2, [3] 4FSK=0, [2] MANCH=0, [1:0] LENGTH=3 (4B)
    sync_cfg = (2 << 4) | 0x03
    assert sync_cfg == 0x23
    assert (sync_cfg & 0x08) == 0  # 4FSK must be 0 for 2-FSK

    # Si4463 SYNC_BITS bit-reversal for 0xD3 0x91 0xD3 0x91
    def bitrev8(v: int) -> int:
        return int(f"{v:08b}"[::-1], 2)

    assert [bitrev8(b) for b in (0xD3, 0x91, 0xD3, 0x91)] == [0xCB, 0x89, 0xCB, 0x89]


def test_openverisure_cc1101_crc16_vector() -> None:
    # Standard CC1101 CRC-16 check on "123456789" (poly 0x8005, init 0xFFFF, no ref/xor) = 0xAEE7
    assert cc1101_crc16(b"123456789") == 0xAEE7
    # Verify deterministic 24-byte frame CRC
    payload = b"SAMPLE01" + bytes(range(16))
    assert cc1101_crc16(payload) == 0x3209


def test_svk_battery_pct_curve() -> None:
    def mv_to_pct(mv: int) -> int:
        if mv <= 3300:
            return 0
        if mv >= 4500:
            return 100
        return ((mv - 3300) * 100 + 600) // 1200

    assert mv_to_pct(3000) == 0
    assert mv_to_pct(3300) == 0
    assert mv_to_pct(3900) == 50
    assert mv_to_pct(4500) == 100
    assert mv_to_pct(4700) == 100


def test_nfc_iso14443a_uid_bcc() -> None:
    uid = bytes([0x04, 0xA2, 0x5B, 0x1C])
    bcc = uid[0] ^ uid[1] ^ uid[2] ^ uid[3]
    cl1 = uid + bytes([bcc])
    assert (cl1[0] ^ cl1[1] ^ cl1[2] ^ cl1[3]) == cl1[4]
    bad = uid + bytes([bcc ^ 0x01])
    assert (bad[0] ^ bad[1] ^ bad[2] ^ bad[3]) != bad[4]
