# The UV-21 Pro Rust port's record

The Rust port (`radios/uv21/fw`, a GPL-3 fork of bf-5rh-firmware-open) left the tree at stage E
of the move to C (the plan "Blowfang: from Rust to C, radio by radio"). These are the runs it made
in the emulated board just before it left, so the C base (`radios/uv21/base`) is still held to it:
`sim/uv21/equiv.py`'s `rust_record(NAME)` reads one back exactly as `run_script` returned it, and
`compare()` judges the C base's run against it stream by stream (RF chip, panel commands and
pixels, cable lines, SPI flash, pins, setup registers).

Each file is data the emulator measured (register writes, CRCs of pixel bytes, console lines with
build ids and stack counts masked). No radio's calibration is in them: the "calibrated" runs use
the made-up SPI flash of `tests/test_uv21_base.py`'s `nor_fixture()`.

| File | Script | Used by |
|---|---|---|
| `main` | `equiv.SCRIPT`: boot, SURF, every kind of key, a typed frequency, the band switch, PTT, `um ?`, a CW wake, the bootloader's frames | test_uv21_equiv.py |
| `power-blank`, `power-calibrated` | `equiv.POWER_OFF` on a blank and a calibrated SPI flash | test_uv21_equiv.py, test_uv21_base.py |
| `sense-off-at-boot` | `equiv.SENSE_OFF_AT_BOOT` | test_uv21_equiv.py |
| `boot-{fast,bitbus}-{blank,calibrated}` | `test_uv21_base.BOOT`, fast bus and bit by bit | test_uv21_base.py |
| `surf-keys` | `test_uv21_base.SURF_KEYS` | test_uv21_base.py |
| `surf-calibrated-tune` | `test_uv21_base.CALIBRATED_TUNE`, calibrated | test_uv21_base.py |
| `module-upload` | `test_uv21_base.upload_script()` (hello.c over the cable, the `Fine` recorder) | test_uv21_base.py |

How they were made: the Rust port of blowfang commit `0d9cc113` (the head of stage D, PR #383,
merged to main as `b74d66a8`;
`make -C radios/uv21 port`, keyed with the test key), run with `equiv.run_script` for each row and
written with `equiv.save_record` (gzip with no time stamp, so the same run gives the same bytes).
Each was read back and found equal to the run, and the C base of the same commit equalled every
one. A few values the tests compare are not runs and sit in the tests as numbers measured on the
same image (key numbers, backlight off times, the clock registers' last values).

When the C base changes on purpose, what it does differs from these records: either the test
stops comparing that part (and says why), or the record is remade from the C base and this file
says so. A record remade from C no longer speaks for the Rust port.
