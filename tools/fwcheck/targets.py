"""What tools/fw_check.py checks, image by image: where each ELF comes from, its stack's bounds and
the settings the stack check needs, and its write rules. Every setting that lets something through
says why, next to it, so a reviewer can judge it (tools/fwcheck/README.md).
SPDX-License-Identifier: MIT
"""

# ---- shared facts -------------------------------------------------------------------------------
# STM32/AT32 flash unlock keys (FPEC KEYR, and the option-byte keys): an image that never carries
# them can never unlock the MCU's own flash for writing
FLASH_KEYS = [
    (0x45670123, "flash unlock key 1"),
    (0xCDEF89AB, "flash unlock key 2"),
    (0x08192A3B, "option-byte unlock key 1"),
    (0x4C5D6E7F, "option-byte unlock key 2"),
]
# SPI NOR commands that change the chip: write enable, page program, the erases, status writes
NOR_WRITE_OPS = {
    0x06,
    0x02,
    0x20,
    0x52,
    0xD8,
    0xC7,
    0x60,
    0x01,
    0x31,
    0x11,
}
# reads: read, fast read, JEDEC ID, status 1/2, release from power-down, the dummy byte
NOR_READ_OPS = {
    0x03,
    0x0B,
    0x9F,
    0x05,
    0x35,
    0xAB,
    0xFF,
}

# ---- UV-21 Pro (AT32F421, BK4829) ---------------------------------------------------------------
UV21_RF_PINS = [
    0x13,           # RF_SCN, PB3 (radios/uv21/bringup/board.h)
    0x15,           # RF_SCK, PB5
    0x16,           # RF_SDA, PB6
]
UV21_FLASH_RULES = [
    # FLASH_PSR (0x40022000, wait states) is the one flash-controller register the base sets
    (0x40022004, 0x40022400, "the flash controller past FLASH_PSR", set()),
    (0x1FFFF800, 0x20000000, "the option bytes", set()),
    (0x08000000, 0x08010000, "the MCU's flash", set()),
]

TARGETS = {
    "uv21-base": {
        "radio": "uv21",
        "elf": "radios/uv21/build/base.elf",
        "build": "make -C radios/uv21 base",
        "stack": {
            "top": "_estack",
            "bottom": "_ebss",
            "vectors": "vectors",
            "fpu": False,
            "margin": 64,
            # USART1 (the console) and Fault (every fault vector) are the only handlers
            "levels": [
                ["USART1"],
                ["Fault"],
            ],
            "module_call_in": [
                "run_image",
            ],
            "api_table": "um_api",
            "recursion": {
                "hedge": (8, "surf_rx1.inc hedge(i <= C) calls hedge(NV - i), above C, which returns"
                             " without calling again: one more 8 B frame"),
            },
            "indirect": {
                "synth": ([], "sotto's fx_yield hook: the base never sets it (sp_set_yield is called"
                              " only by the emulator bench, radios/uv21/sotto/bench_uv21.py)"),
            },
        },
        "writes": {
            "min_known_stores": 100,
            "forbid_stores": UV21_FLASH_RULES,
            "forbid_words": FLASH_KEYS,
            "forbid_symbols": [
                (r"^nor_(write|erase|program)", "SPI flash write code"),
            ],
            "sinks": [
                {
                    "addr": 0x4001300C,
                    "label": "SPI1 data (the SPI flash)",
                    "writers": ["xfer"],
                    "values": NOR_READ_OPS,
                    "forbid_values": NOR_WRITE_OPS,
                    "arg": 0,
                    "arg_mask": 0xFF,
                },
            ],
            # the RF chip's bus: bytes go out only through the driver's two transactions, and a
            # register write passes the gate first (c/common/bk4829.c built with BK_TX: tx.c's
            # bk_tx_gate, bk_rx_only's word whenever the radio isn't keyed; its keyed rules are
            # tests/test_uv21_tx.py's)
            "callers_only": {
                "bk_write_bits": ["bk_read_reg", "bk_write_reg"],
            },
            "guarded": [
                ("bk_write_reg", "bk_tx_gate", "bk_write_bits"),
            ],
            "arg_rules": [
                {
                    "label": "the RF chip's bus pins",
                    "callee": "gpio_set",
                    "arg": 0,
                    "values": UV21_RF_PINS,
                    "callers": ["bk_scn", "bk_sck", "bk_sda", "bk_pins_init"],
                    "unknown_ok": {
                        # the keypad's pin tables (radios/uv21/base/keys.c), checked to hold no RF pin
                        "keys_init": [("cols", 4), ("rows", 4)],
                        "keys_poll": [("cols", 4), ("rows", 4)],
                        "cols_idle": [("cols", 4), ("rows", 4)],
                    },
                },
            ],
        },
    },
    "uv32-base": {
        "radio": "uv32",
        "elf": "radios/uv32/build/base.elf",
        "build": "make -C radios/uv32 base",
        "stack": {
            # radios/uv32/base/base.ld: the 4 KB below the bootloader's jump table
            "top": "_estack",
            "bottom": "_sstack",
            "vectors": "vectors",
            "fpu": False,
            "margin": 64,
            # no interrupt yet (base.ld): the vector table is the stack top and Reset
            "levels": [],
            "recursion": {
                "hedge": (8, "surf_rx1.inc hedge(i <= C) calls hedge(NV - i), above C, which returns"
                             " without calling again: one more 8 B frame"),
            },
        },
        "writes": {
            "min_known_stores": 50,
            # FT32F072 (an STM32F072 work-alike): FLASH_ACR first, then the keys and control
            "forbid_stores": [
                (0x40022004, 0x40022400, "the flash controller past FLASH_ACR", set()),
                (0x1FFFF800, 0x20000000, "the option bytes", set()),
                (0x08000000, 0x08020000, "the MCU's flash", set()),
            ],
            "forbid_words": FLASH_KEYS,
            "callers_only": {
                "bk_write_bits": ["bk_read_reg", "bk_write_reg"],
            },
            "guarded": [
                ("bk_write_reg", "bk_rx_only", "bk_write_bits"),
            ],
            "arg_rules": [
                {
                    "label": "the RF chip's bus pins",
                    "callee": "gpio_set",
                    "arg": 0,
                    "values": [
                        0x2F,       # RF_SCN, PC15 (radios/uv32/bringup/board.h)
                        0x2D,       # RF_SCK, PC13
                        0x2E,       # RF_SDA, PC14
                    ],
                    "callers": ["bk_scn", "bk_sck", "bk_sda", "bk_pins_init"],
                    # out(pin, level) in bk.c, main.c and panel.c: level first, then drive
                    "wrappers": ["out"],
                    "unknown_ok": {
                        "bk_tune": "the receive path's switch pins, RX_VHF or RX_UHF picked by band (bk.c)",
                        "keys_next": [("rows", 1), ("cols", 1)],
                        "panel_init": "PIN(LCD_DATA_PORT, LCD_DATA_SHIFT + i), the panel's data bus PB8-PB15",
                    },
                },
            ],
        },
    },
    "uv21-mods": {
        "radio": "uv21",
        "base": "uv21-base",
        "builder": "uv21mod",
        "sources": "radios/uv21/mod/*.c",
        "entry": "um_main",
        "min_modules": 10,
        "writes": {
            "min_known_stores": 0,
            "forbid_stores": UV21_FLASH_RULES + [
                # GPIOB's output register sets every pin at once: a module never writes it
                (0x48000414, 0x48000418, "GPIOB's output register (the RF chip's bus pins)", set()),
            ],
            # The RF chip is reached only through the API (um_api_t), whose writes pass the
            # receive-only gate: no module drives the chip's select (PB3) or clock (PB5). SDA (PB6)
            # is shared with the FM chip's I2C (fmprobe, fmrds, i2cpeek toggle it), which the RF chip
            # ignores while its select is high.
            "masked_stores": [
                (0x48000418, "GPIOB set/reset (RF_SCN, RF_SCK)", 0x00280028),
                (0x48000428, "GPIOB reset (RF_SCN, RF_SCK)", 0x0028),
            ],
            "forbid_words": FLASH_KEYS,
        },
        "defines": {
            # a register sweep's settings, as the bench's example job gives them
            "regsweep.c": [
                "SW_REG=0x1F",
                "SW_VALS=0x1657,0xC65A",
                "SW_HZ=439500000",
            ],
        },
    },
    "uv380-ortx-mods": {
        "radio": "uv380-openrtx",
        "builder": "uv380mod",
        "sources": "firmware/uv380-openrtx/mod/*.c",
        "entry": "uv_main",
        "min_modules": 50,
        # ortx_mod.h: a module runs in the probe's thread, "Stack: about 5 KB" (6 KB thread, the
        # probe's own frames below the call). OpenRTX's API functions (snprintf for fmt, its
        # drivers) are built in OpenRTX's own container and not measured here, so 2 KB of it is
        # kept for them and a module's own code gets the rest.
        "room": 5120 - 2048,
        "room_why": "ortx_mod.h's 5 KB less 2 KB kept for OpenRTX's API calls, which aren't measured",
        "writes": {
            "min_known_stores": 0,
            "forbid_stores": [
                (0x40023C00, 0x40024000, "the STM32F405's flash interface", set()),
                (0x08000000, 0x08100000, "the MCU's flash", set()),
                (0x1FFFC000, 0x1FFFC010, "the option bytes", set()),
            ],
            "forbid_words": FLASH_KEYS,
        },
        "writes_for": {
            # dfuboot (tools/uv380_dfu.py enter): erases sector 3 so TYT's bootloader stays in DFU
            # mode, and nothing else. Its flash stores are checked value by value instead.
            "dfuboot.c": {
                "forbid_stores": [
                    (0x40023C00, 0x40023C04, "FLASH_ACR", set()),
                    (0x40023C14, 0x40024000, "the flash interface past FLASH_CR (OPTKEYR, OPTCR)", set()),
                    (0x08000000, 0x08100000, "the MCU's flash", set()),
                ],
                "forbid_words": FLASH_KEYS[2:],
                "store_values": [
                    {"addr": 0x40023C04, "label": "FLASH_KEYR", "min": 2,
                     "test": lambda v: None if v in (0x45670123, 0xCDEF89AB) else "not an unlock key"},
                    {"addr": 0x40023C0C, "label": "FLASH_SR", "min": 1,
                     "test": lambda v: None if v is not None and v & ~0xF3 == 0 else "not a clear of its flags"},
                    {"addr": 0x40023C10, "label": "FLASH_CR", "min": 3, "test": "stm32f4_cr"},
                ],
            },
        },
    },
    # The K6 (KD32F328, Cortex-M0): Rust base (radios/k6/fw) with the C library linked in. Every
    # image build.sh makes takes RAM modules, so a module gets the least room any of them leaves.
    # Only the path to the module call is checked, not the whole image: EXPLORE's code pages are
    # loaded from the SPI flash into RAM and called through pointers (explore::ffi), out of sight
    # of the image's own machine code.
    "k6-base": {
        "radio": "k6",
        "elfs": "firmware/k6-aura/out/aura-*.elf",
        "min_images": 8,
        "mcpu": "cortex-m0",
        "build": "TABLE=0 sh firmware/k6-aura/build.sh",
        "stack": {
            "top": "_stack_start",
            "bottom": "__euninit",          # pager.rs run_module measures the same room
            "reset": "Reset",
            "vectors": [
                "__RESET_VECTOR",
                "__EXCEPTIONS",
                "__INTERRUPTS",
            ],
            "fpu": False,
            "margin": 64,
            "levels": [
                ["USART1"],
                # hal::txdog puts TIM14 in the SRAM vector table (not in the image's own)
                ["aura::hal::txdog::tim14?"],
                ["HardFault", "DefaultHandler"],
            ],
            "module_call_in": [
                "km_run",
            ],
            "api_table": "aura::app::pager::MOD_API",
            "optional_names": True,         # the images differ in what they link (synth: not in explore)
            "skip_total": "EXPLORE's code pages run from RAM, called through pointers the image can't show",
            "recursion": {
                "aura::app::pager::api_in": (40, "knob -> mod_tx_off -> api_in -> knob: knob cleared"
                                                 " knob_at first, so the second knob returns at once"
                                                 " (api_in 8 B + knob 24 B + a leaf)"),
            },
            "indirect": {
                "aura::out::fmt": (["re:^<.* as aura::out::Sink>::bytes$"],
                                   "out.rs: fmt writes to a &mut dyn Sink, whose only method is bytes"),
                "aura::out::pad": (["re:^<.* as aura::out::Sink>::bytes$"], "the same dyn Sink"),
                "re:^display_interface_spi::send_u8::": (["vtable:12"],
                    "DataFormat::U8Iter's &mut dyn Iterator<Item = u8>: next, the first method"),
                "synth": (["aura::app::pager::fifo_yield"],
                          "sotto's fx_yield hook: sp_set_yield(Some(fifo_yield)) is the only setting"),
                "fx_oa_block": (["aura::app::pager::fifo_yield"], "the same hook"),
            },
            "stop": {
                "core::panicking::panic_fmt": (0, "a panic resets the radio (panic handler): its depth"
                                                  " isn't room a module shares"),
            },
        },
    },
    "k6-mods": {
        "radio": "k6",
        "base": "k6-base",
        "builder": "k6mod",
        "sources": "c/k6/mod/*.c",
        "entry": "k6_main",
        "min_modules": 100,
        # Not yet a gate: the base's API functions reach code the image can't show (EXPLORE's RAM
        # pages, a module's own screen-tap hook) and some module calls into the API table aren't
        # placed, so the totals run high. The writes rules below do gate.
        "stack_report_only": "the K6 base's API depths include RAM pages and hooks the image can't show",
        "writes": {
            "min_known_stores": 0,
            "forbid_stores": [
                # FLASH_ACR (0x40022000, wait states and prefetch) is set by acrprobe, pfprobe and the
                # mic modules; everything past it (keys, status, control, address) is forbidden
                (0x40022004, 0x40022400, "the KD32F328's flash interface past FLASH_ACR", set()),
                (0x08000000, 0x08020000, "the MCU's flash", set()),
                (0x1FFF0000, 0x1FFF1000, "the system memory and option bytes", set()),
            ],
            "forbid_words": FLASH_KEYS,
        },
    },
}


def stm32f4_cr(v):
    """an STM32F405 FLASH_CR value dfuboot may write: lock, or a sector erase of sector 3 (the
    application's first sector), never a mass erase, a program, or sectors 0-2 (TYT's bootloader)"""
    if v is None:
        return "a value the code doesn't fix"
    if v == 1 << 31:
        return None                       # LOCK
    if v & (1 << 2):
        return "MER: a mass erase"
    if v & (1 << 0):
        return "PG: a program"
    if v & (1 << 1) and (v >> 3) & 0xF != 3:
        return f"SER of sector {(v >> 3) & 0xF}, not 3"
    if not v & (1 << 1):
        return "neither LOCK nor a sector erase"
    return None


CHECKS = {
    "stm32f4_cr": stm32f4_cr,
}
