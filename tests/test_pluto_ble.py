"""tools/pluto_ble.py: Bluetooth LE advertising read from IQ without a Pluto (synthetic GFSK):
the packet's bits against the specification's own sample, and one advertiser's carrier error,
deviation and level measured among others and noise."""
import os
import sys

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import pluto_ble as pl  # noqa: E402

MINI = "C2:46:4D:49:4E:01"
LAMP = "11:22:33:44:55:66"


def air(bursts, fs=pl.RATE, seconds=0.05, snr_db=25.0, seed=3):
    """bursts: (start s, bits, offset Hz, deviation Hz, amplitude) -> IQ with noise"""
    rng = np.random.default_rng(seed)
    n = int(seconds * fs)
    x = np.zeros(n, complex)
    for t, bits, off, dev, amp in bursts:
        y = pl.modulate(bits, fs, dev, off) * amp
        k = int(t * fs)
        x[k: k + len(y)] += y
    s = 10 ** (-snr_db / 20) / np.sqrt(2)
    return (x + s * (rng.standard_normal(n) + 1j * rng.standard_normal(n))).astype(np.complex64)


def test_whitening_and_crc_are_the_link_layers():
    # channel 37's sequence as the sniffers' tables have it (8D D2 57 A1 ...), its period of
    # 127, and a packet's CRC: the register run over the PDU and then its CRC bits ends at zero
    w = pl.whitening(37, 254)
    assert np.array_equal(w[:127], w[127:])
    assert pl.bytes_of(w[:64]) == bytes.fromhex("8dd257a13da766b0")
    assert not np.array_equal(pl.whitening(38, 127), w[:127])
    pdu = pl.adv_pdu(MINI, b"\x02\x01\x06")
    c = pl.crc24(pdu)
    # running the same register over the PDU and then its CRC bits ends at zero
    crc = 0x555555
    for b in np.concatenate([pl.bits_of(pdu), c]):
        top = (crc >> 23) & 1
        crc = (crc << 1) & 0xFFFFFF
        if top ^ int(b):
            crc ^= 0x00065B
    assert crc == 0


def test_head_is_the_preamble_and_access_address():
    h = pl.head_bits()
    assert h[:8].tolist() == [0, 1, 0, 1, 0, 1, 0, 1]       # the access address starts with a 0
    assert pl.bytes_of(h[8:]) == bytes.fromhex("d6be898e")


def test_one_packet_read_back():
    pdu = pl.adv_pdu(MINI, b"\x02\x01\x06\x0e\x09BLOWFANG MINI")
    iq = air([(0.010, pl.packet_bits(pdu), 0.0, 250e3, 1.0)])
    got = pl.packets(iq)
    assert [q["pdu"] for q in got] == [pdu]
    assert abs(got[0]["offset_hz"]) < 3e3
    assert abs(got[0]["dev_hz"] - 250e3) < 15e3


@pytest.mark.parametrize("off", [-90e3, -35e3, 20e3, 110e3])
def test_carrier_error_measured(off):
    pdu = pl.adv_pdu(MINI, b"\x02\x01\x06")
    iq = air([(0.004 + 0.009 * i, pl.packet_bits(pdu), off, 240e3, 0.5) for i in range(5)], snr_db=20.0)
    out = pl.read(iq, pl.RATE, 37, MINI)
    assert out["packets"] == 5
    assert abs(out["offset_hz"] - off) < 3e3
    assert abs(out["dev_hz"] - 240e3) < 15e3


def test_the_asked_one_among_others_and_nothing_else_named():
    mine = pl.packet_bits(pl.adv_pdu(MINI, b"\x02\x01\x06"))
    lamp = pl.packet_bits(pl.adv_pdu(LAMP, b"\x05\x09lamp", kind=2, random_addr=False))
    iq = air([(0.003, mine, 60e3, 250e3, 0.3),
              (0.012, lamp, -8e3, 250e3, 1.0),
              (0.021, mine, 60e3, 250e3, 0.3),
              (0.030, lamp, -8e3, 250e3, 1.0),
              (0.039, mine, 60e3, 250e3, 0.3)], snr_db=30.0)
    out = pl.read(iq, pl.RATE, 37, MINI)
    assert out["packets"] == 3 and out["kinds"] == [0]
    assert abs(out["offset_hz"] - 60e3) < 3e3
    assert out["others"]["packets"] == 2 and out["others"]["advertisers"] == 1
    assert abs(out["others"]["offset_median_hz"] + 8e3) < 3e3
    # level: 0.3 amplitude = -10.5 dBFS, and the floor well under it
    assert abs(out["level_dbfs"] + 10.5) < 1.0
    assert out["floor_dbfs"] < out["level_dbfs"] - 15
    text = repr(out).lower()
    assert "11:22" not in text and "665544" not in text and "lamp" not in text


def test_noise_and_a_damaged_packet_give_nothing():
    bits = pl.packet_bits(pl.adv_pdu(MINI, b"\x02\x01\x06")).copy()
    bits[70] ^= 1                                           # one bit of the address wrong: the CRC says so
    iq = air([(0.010, bits, 0.0, 250e3, 1.0)])
    assert pl.packets(iq) == []
    assert pl.packets(air([])) == []


def test_another_channel_is_whitened_its_own_way():
    pdu = pl.adv_pdu(MINI, b"\x02\x01\x06")
    iq = air([(0.010, pl.packet_bits(pdu, 39), 0.0, 250e3, 1.0)])
    assert pl.packets(iq, channel=37) == []
    assert [q["pdu"] for q in pl.packets(iq, channel=39)] == [pdu]


def test_blocks_overlap_so_a_packet_on_the_seam_counts_once():
    pdu = pl.adv_pdu(MINI, b"\x02\x01\x06")
    b = pl.packet_bits(pdu)
    fs = pl.RATE
    iq = air([(0.0199, b, 10e3, 250e3, 1.0), (0.031, b, 10e3, 250e3, 1.0)], seconds=0.06)
    out = pl.read(iq, fs, 37, MINI, block_s=0.02)
    assert out["packets"] == 2


def test_cs16_is_the_plutos_int16_pairs():
    raw = np.array([2048, 0, 0, -2048, 1024, 1024], np.int16).tobytes()
    assert np.allclose(pl.from_cs16(raw), [1 + 0j, 0 - 1j, 0.5 + 0.5j])


def test_by_data_gives_the_carrier_at_each_value_a_radio_says():
    # a radio stepping its crystal's capacitors, the value in the last byte of its advertising data
    steps = [(3, 95e3), (9, 12e3), (14, -40e3)]
    bursts = []
    for i, (cap, off) in enumerate(steps):
        pdu = pl.adv_pdu(MINI, b"\x02\x01\x06\x04\xff\xff\xff" + bytes([cap]))
        bursts += [(0.003 + 0.02 * i + 0.006 * k, pl.packet_bits(pdu), off, 250e3, 0.5) for k in range(3)]
    out = pl.read(air(bursts, seconds=0.07), pl.RATE, 37, MINI, by_data=True)
    got = {int(k[-2:], 16): v for k, v in out["by_data"].items()}
    assert sorted(got) == [3, 9, 14]
    for cap, off in steps:
        assert got[cap]["packets"] == 3 and abs(got[cap]["offset_hz"] - off) < 3e3


def test_reader_takes_the_capture_in_pieces_of_any_size():
    pdu = pl.adv_pdu(MINI, b"\x02\x01\x06")
    b = pl.packet_bits(pdu)
    iq = air([(0.004 + 0.011 * i, b, 30e3, 250e3, 1.0) for i in range(6)], seconds=0.075)
    r = pl.Reader(pl.RATE, 37, block_s=0.02)
    for k in range(0, len(iq), 7001):
        r.feed(iq[k: k + 7001])
    out = r.end(MINI)
    assert out["packets"] == 6 and abs(out["offset_hz"] - 30e3) < 3e3


def test_rx_hz_listens_off_the_channel_with_its_whitening(monkeypatch, tmp_path):
    """rx --hz: the capture on another frequency (the Mini's adverts on 2405 MHz), read with
    --channel's whitening; outside the 2.4 GHz band refused"""
    import pluto_bench
    seen = {}

    def cap(seconds, hz, gain, uri, rate, sink, raw, rx_bw):
        seen["hz"] = hz
        return np.zeros(0, np.complex64), {"xo": None, "utc": "x"}
    monkeypatch.setattr(pluto_bench, "capture", cap)
    out = tmp_path / "x.json"
    pl.main(["rx", str(out), "--addr", "C2:46:4D:49:4E:01", "--hz", "2405000000", "--seconds", "1"])
    assert seen["hz"] == 2_405_000_000
    pl.main(["rx", str(out), "--addr", "C2:46:4D:49:4E:01", "--channel", "38", "--seconds", "1"])
    assert seen["hz"] == pl.ADV_HZ[38]
    with pytest.raises(SystemExit):
        pl.main(["rx", str(out), "--addr", "C2:46:4D:49:4E:01", "--hz", "2500000000"])

