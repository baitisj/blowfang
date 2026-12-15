"""tools/bench_esp32.py against a stand-in esptool: identify, console masking, backup with its
partition table and app descriptions, and the flash's refusals (no identify, no backup, the wrong
chip or revision, a different sha256)."""
import json
import os
import stat
import struct
import sys
import textwrap

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import bench_esp32 as be  # noqa: E402

MAC = "30:ed:a0:12:34:56"
FLASH = 4 << 20


def part_entry(label, typ, sub, off, size):
    return b"\xaa\x50" + bytes([typ, sub]) + struct.pack("<II", off, size) + label.encode().ljust(16, b"\0") \
        + struct.pack("<I", 0)


def app_image(project, extra=b""):
    hdr = bytearray(b"\xe9\x03\x02\x40" + b"\0" * 4 + b"\0" * 4 + struct.pack("<H", 18) + b"\0" * 10)
    seg = struct.pack("<II", 0x40000020, 256)
    desc = bytearray(256)
    struct.pack_into("<I", desc, 0, 0xABCD5432)
    desc[16:16 + 6] = b"v1.2.3"
    desc[48:48 + len(project)] = project.encode()
    desc[80:88] = b"10:00:00"
    desc[96:107] = b"Nov 10 2026"
    desc[112:118] = b"v5.5.1"
    return bytes(hdr) + seg + bytes(desc) + extra


def flash_blob():
    b = bytearray(b"\xff" * FLASH)
    boot = bytearray(b"\xe9" + b"\0" * 11 + struct.pack("<H", 18) + b"\0" + struct.pack("<HH", 100, 199))
    b[0x2000:0x2000 + len(boot)] = boot
    t = part_entry("nvs", 1, 2, 0x9000, 0x6000) + part_entry("factory", 0, 0, 0x10000, 0x200000) \
        + part_entry("storage", 1, 0x82, 0x210000, 0x100000)
    b[0x8000:0x8000 + len(t)] = t
    app = app_image("esp_brookesia_phone", b"ESP-Brookesia v0.4.2 lvgl LVGL v8.4.0 nimble esp_hosted app store")
    b[0x10000:0x10000 + len(app)] = app
    return bytes(b)


@pytest.fixture
def fake(tmp_path, monkeypatch):
    blob = tmp_path / "board.bin"
    blob.write_bytes(flash_blob())
    calls = tmp_path / "calls.txt"
    script = tmp_path / "esptool"
    script.write_text(textwrap.dedent(f"""\
        #!{sys.executable}
        import sys, shutil
        a = sys.argv[1:]
        open({str(calls)!r}, "a").write(" ".join(a) + "\\n")
        if "flash_id" in a:
            print("esptool v5.7.0")
            print("Connected to ESP32-P4 on /dev/ttyACM9:")
            print("Chip type:          ESP32-P4 (revision v1.3)")
            print("MAC:                {MAC}")
            print("Manufacturer: c8")
            print("Device: 4019")
            print("Detected flash size: 4MB")
        elif "read_flash" in a:
            for p in (10, 50, 100):
                print(f"Reading ... ({{p}} %)")
            shutil.copy({str(blob)!r}, a[-1])
        elif "verify_flash" in a:
            print("Verification successful (digest matched).")
        elif "write_flash" in a:
            print("Wrote ... Hash of data verified.")
        """))
    script.chmod(script.stat().st_mode | stat.S_IEXEC)
    monkeypatch.setenv("ESPTOOL", str(script))
    port = tmp_path / "ttyACM9"
    port.write_text("")
    out = tmp_path / "run"
    out.mkdir()
    return {"port": str(port), "out": str(out), "calls": calls, "tmp": tmp_path,
            "state": str(tmp_path / "state.json"), "private": str(tmp_path / "private" / "job1")}


def test_identify_masks_the_mac(fake, capsys):
    assert be.main(["identify", "--port", fake["port"], "--out", fake["out"]]) == 0
    rec = json.load(open(os.path.join(fake["out"], "identify-esp32.json")))
    assert rec["ok"] and rec["chip"] == "ESP32-P4" and rec["revision"] == "v1.3" and rec["revision_full"] == 103
    assert rec["flash_size"] == FLASH and rec["board"] == be.board_id(MAC)
    out = capsys.readouterr().out
    assert MAC not in out and MAC not in json.dumps(rec) and "<mac>" in out
    assert "--before default_reset" in fake["calls"].read_text()


def backup(fake):
    be.main(["identify", "--port", fake["port"], "--out", fake["out"]])
    return be.main(["backup", "--port", fake["port"], "--out", fake["out"], "--private", fake["private"],
                    "--state", fake["state"]])


def test_backup_describes_the_firmware(fake):
    assert backup(fake) == 0
    rec = json.load(open(os.path.join(fake["out"], "backup.json")))
    assert rec["verified"] and rec["size"] == FLASH and rec["path"] == "(on hamlet)"
    assert [p["label"] for p in rec["partitions"]] == ["nvs", "factory", "storage"]
    app = rec["apps"][0]
    assert app["desc"]["project"] == "esp_brookesia_phone" and app["desc"]["idf"] == "v5.5.1"
    assert app["markers"]["esp-brookesia"] >= 1 and "lvgl-v8" in app["markers"] and "nimble" in app["markers"]
    assert app["brookesia_versions"] == ["0.4.2"]
    st = json.load(open(fake["state"]))
    assert st[be.board_id(MAC)][0]["verified"] and os.path.isfile(st[be.board_id(MAC)][0]["path"])


def test_backup_needs_identify(fake):
    assert be.main(["backup", "--port", fake["port"], "--out", fake["out"], "--private", fake["private"],
                    "--state", fake["state"]]) == 2


def image(fake, lo=100, hi=199, chip=18, size=0x40000):
    b = bytearray(b"\xff" * size)
    b[0x2000] = 0xE9
    struct.pack_into("<H", b, 0x2000 + 12, chip)
    struct.pack_into("<HH", b, 0x2000 + 15, lo, hi)
    p = fake["tmp"] / "img.bin"
    p.write_bytes(bytes(b))
    import hashlib
    return str(p), hashlib.sha256(bytes(b)).hexdigest()


def flash(fake, *extra):
    return be.main(["flash", "--port", fake["port"], "--out", fake["out"], "--state", fake["state"]] + list(extra))


def test_flash_needs_a_backup_of_this_board(fake):
    be.main(["identify", "--port", fake["port"], "--out", fake["out"]])
    p, h = image(fake)
    assert flash(fake, "--image", p, "--sha256", h) == 2
    assert "write_flash" not in fake["calls"].read_text()


def test_flash_after_backup(fake):
    assert backup(fake) == 0
    p, h = image(fake)
    assert flash(fake, "--image", p, "--sha256", h) == 0
    rec = json.load(open(os.path.join(fake["out"], "flash.json")))
    assert rec["ok"] and rec["image_sha256"] == h
    assert "write_flash --flash_mode keep --flash_freq keep --flash_size keep 0x0" in fake["calls"].read_text()


@pytest.mark.parametrize("kw,why", [
    ({"lo": 300, "hi": 399}, "revisions"),
    ({"chip": 9}, "chip id"),
])
def test_flash_refuses_an_image_for_another_chip(fake, kw, why, capsys):
    assert backup(fake) == 0
    p, h = image(fake, **kw)
    assert flash(fake, "--image", p, "--sha256", h) == 2
    assert why in capsys.readouterr().out


def test_flash_refuses_another_sha(fake):
    assert backup(fake) == 0
    p, _ = image(fake)
    assert flash(fake, "--image", p, "--sha256", "0" * 64) == 2


def test_restore_the_backup(fake):
    assert backup(fake) == 0
    assert flash(fake, "--restore", "job1") == 0
    assert flash(fake, "--restore", "nojob") == 2


def test_console_reads_and_masks(fake, monkeypatch):
    r, w = os.pipe()
    os.write(w, f"I (25) boot: ESP-IDF v5.5.1\r\nwifi mac {MAC}\r\n".encode())
    os.close(w)
    monkeypatch.setattr(be, "open_raw", lambda port, baud=115200: r)
    monkeypatch.setattr(be, "set_lines", lambda *a, **k: None)
    assert be.main(["console", "--port", fake["port"], "--out", fake["out"], "--seconds", "1"]) == 0
    text = open(os.path.join(fake["out"], "console.txt")).read()
    assert "ESP-IDF v5.5.1" in text and MAC not in text


def test_console_sends_lines(fake, monkeypatch):
    import socket
    ours, board = socket.socketpair()
    board.sendall(b"I (25) boot: ESP-IDF v5.5.1\r\n")
    monkeypatch.setattr(be, "open_raw", lambda port, baud=115200: os.dup(ours.fileno()))
    monkeypatch.setattr(be, "set_lines", lambda *a, **k: None)
    monkeypatch.setattr(be, "SEND_GAP_S", 0.1)
    args = ["console", "--port", fake["port"], "--out", fake["out"], "--seconds", "1",
            "--no-reset", "--send-after", "0.1", "--send", "pig show", "--send", "pig thresh 11.0"]
    assert be.main(args) == 0
    board.setblocking(False)
    assert board.recv(4096) == b"pig show\r\npig thresh 11.0\r\n"


@pytest.mark.parametrize("bad", [
    "pig\x1bthresh",
    "pig; reboot",
    "x" * 49,
])
def test_console_refuses_odd_lines(fake, bad):
    assert be.main(["console", "--port", fake["port"], "--out", fake["out"], "--seconds", "1",
                    "--send", bad]) == 2


def test_console_refuses_too_many_lines(fake):
    sends = []
    for i in range(be.SEND_MAX + 1):
        sends += ["--send", f"pig show {i}"]
    assert be.main(["console", "--port", fake["port"], "--out", fake["out"], "--seconds", "1"] + sends) == 2
