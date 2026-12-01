//! UV-21 Pro RAM modules over the cable (the operator, 2026-11-24: "The rest of the twiddling of
//! these registers can be done from a RAM module ... that, my good Claude, can be automated!").
//!
//! A module is position-independent Thumb code (radios/uv21/mod, built by modem/uv21mod.py) that
//! runs once in the 12 KB RAM arena (hal::arena) and returns. It reaches the radio only through
//! `UmApi`, whose register writes pass the RF driver's receive-only filter like every other write.
//! Nothing is kept: the next upload replaces it, and a power cycle clears it. The SPI flash isn't
//! touched.
//!
//! The upload is text lines on the K-plug serial line, each answered on a line of its own. SURF's
//! housekeeping reads the line (`service`); `um b` makes SURF leave, since SURF's state lives in
//! the same arena, and `run_session` takes the rest of the upload and the run. SURF starts again
//! afresh, on its last listening frequency, when the module returns or after 10 s with nothing on
//! the line (`um idle`).
//!
//! | line                    | does                                          | answer             |
//! |-------------------------|-----------------------------------------------|--------------------|
//! | `um ?`                  | asks                                          | `um abi=2 room=3000 stk=SSSS` |
//! | `um b LLLL`             | begins an image of LLLL bytes (hex)           | `um ok b`          |
//! | `um w OOOO HEX.. CCCC`  | bytes at offset OOOO, CRC-16/XMODEM CCCC      | `um ok OOOO`       |
//! | `um r CCCCCCCC`         | runs it, if whole with that CRC-32            | `um run`, the module's lines, `um stk=SSSS`, `um end rrrrrrrr` |
//! | `um s HHHHHHHH [SSSS]`  | [S12] listens for sotto 1200 on HHHHHHHH Hz for SSSS s and plays it (crate::sotto) | `um ok s`, the receiver's `so` lines |
//!
//! stk= is the stack never touched since boot (hal::stackprobe), in bytes: the margin left.
//! Anything wrong answers `um bad ...` and changes nothing. A write must start where the last one
//! ended.
//!
//! Signed, as the K6's and the UV-380's are (Jeff 2026-11-30: modules over the cable by default and
//! over the air for speaker and mic tests, on every radio, signed the same way): the image is
//! c/common/mod_core.h's, magic `U2M` (this table, ABI 2), checked by `mc_check` under the radio's
//! key (the K6's placeholder in the built image, keyed when it is flashed: `uv21_kdh.py flash
//! --key-file`) and refused with a serial not newer than the last module this boot (a replay).
//! `um bad tag` / `key` (the image has no key: modules are off) / `old` / `header`. The same check
//! takes a module that came over the air (crate::sotto, c/common/mod_rx.h), which runs here too.
//!
//! The image: mod_core's 16-byte header (`U2M`, 1, u16 code length, u16 entry offset into the
//! code, u32 serial, level, 0, 0, 0), the code, the 8-byte SipHash tag. The entry is
//! `int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len)`, with `ram` the zeroed rest
//! of the arena above the image (radios/uv21/mod/uv21_mod.h).

use crate::hal::{arena, con, stackprobe, uart, uptime};
use radio_common::wear_leveled::crc16_xmodem;

pub const ABI: u16 = 2;
pub const LEVEL: u16 = 1;
pub const ROOM: usize = arena::BYTES;
/// mod_core.h's header and tag around the code
const HDR: usize = 16;
const TAG: usize = 8;
/// the table this image's modules are built against (uv21_sotto.c UV21_MOD_MAGIC: the same)
const MAGIC: [u8; 3] = *b"U2M";
/// a module gets at least this much RAM above its image (uv21_sotto.c UV21_MOD_RAM_MIN)
const RAM_MIN: usize = 256;
pub const LINE_MAX: usize = 160;

extern "C" {
    /// c/common/mod_core.c: the image's header, the tag under the radio's key, the serial
    fn mc_check(a: *const u8, n: u32, magic: *const u8, level: u32) -> i32;
}
const MC_READY: i32 = 3;

/// radios/uv21/mod/uv21_mod.h's um_api_t (starts with c/common/radio_api.h's shared prefix)
#[repr(C)]
pub struct UmApi {
    pub abi: u16,
    pub level: u16,
    pub say: extern "C" fn(*const u8),
    pub ticks: extern "C" fn() -> u32,
    pub fd_read: extern "C" fn(u8) -> u16,
    pub fd_write: extern "C" fn(u8, u16) -> i32,
    pub delay_us: extern "C" fn(u32),
    pub tune: extern "C" fn(u32, i32),
    pub rx_hz: extern "C" fn() -> u32,
    pub ms: extern "C" fn() -> u32,
    pub front_end: extern "C" fn(i32) -> i32,
}

type Entry = extern "C" fn(*const UmApi, *mut u8, u32) -> i32;

/// an upload that goes quiet this long (ms) is dropped and SURF starts again
const SESSION_IDLE_MS: u32 = 10_000;

/// a partial console line's length while SURF runs; its bytes sit in the arena's top LINE_MAX
/// bytes, which SURF leaves alone (surf.rs asserts it). An upload keeps its line on its stack.
static mut LINE_N: usize = 0;
/// the length `um b` asked for while SURF ran: SURF leaves, then `run_session` begins the upload
static mut PENDING_WANT: usize = 0;
/// [S12] `um s HHHHHHHH SSSS` (or SURF's long 0): listen for a sotto 1200 message on that
/// frequency (Hz, hex) and play it; SURF leaves, and `surf::run` hands the arena to crate::sotto
static mut SOTTO_HZ: u32 = 0;
static mut SOTTO_S: u32 = 0;

/// asks for a sotto 1200 receive (from SURF's key, or the console's `um s`)
pub fn request_sotto(hz: u32, listen_s: u32) {
    unsafe {
        SOTTO_S = listen_s;
        SOTTO_HZ = hz;
    }
}

pub fn sotto_requested() -> bool {
    unsafe { SOTTO_HZ != 0 }
}

/// the receive asked for, once: (Hz, seconds to listen)
pub fn take_sotto() -> Option<(u32, u32)> {
    let hz = unsafe { core::mem::replace(&mut *core::ptr::addr_of_mut!(SOTTO_HZ), 0) };
    if hz == 0 {
        return None;
    }
    unsafe { LINE_N = 0 }; // (the receiver takes the whole arena, the line's bytes with it)
    Some((hz, unsafe { SOTTO_S }))
}

fn block() -> &'static mut [u8; ROOM] {
    arena::slice()
}

pub fn pending() -> bool {
    unsafe { PENDING_WANT != 0 }
}

/// What a console line asks for
enum Step {
    Cont,
    /// in SURF: leave it (`um b`, `um s`)
    Leave,
    /// in an upload: the image is whole and checked (its length, its entry)
    Run(usize, usize),
}

/// Reads the serial line into `buf` and acts on each whole line, until the ring is empty or a
/// line asks for more than a reply. `heard` is set when any byte came in.
fn drain(buf: &mut [u8], line_n: &mut usize, up: &mut (usize, usize), in_surf: bool, heard: &mut bool) -> Step {
    while let Some(b) = uart::take_byte() {
        *heard = true;
        let n = *line_n;
        if b == b'\n' || b == b'\r' {
            *line_n = 0;
            if n > 0 && n <= LINE_MAX {
                let step = handle(&buf[..n], up, in_surf);
                if !matches!(step, Step::Cont) {
                    return step;
                }
            }
        } else if n < LINE_MAX {
            buf[n] = b;
            *line_n = n + 1;
        } else {
            *line_n = LINE_MAX + 1; // too long: dropped at its end
        }
    }
    Step::Cont
}

/// Drains the serial line while SURF runs (its housekeeping). Returns true when `um b` or `um s`
/// has asked for the shared arena, so SURF leaves and `surf::run` hands it on.
pub fn service() -> bool {
    // SAFETY: only from surf::poll, while SURF holds 0..room of the arena, below the top
    // LINE_MAX bytes (asserted in surf.rs)
    let buf = unsafe { arena::tail(LINE_MAX) };
    let line_n = unsafe { &mut *core::ptr::addr_of_mut!(LINE_N) };
    !matches!(drain(buf, line_n, &mut (0, 0), true, &mut false), Step::Cont)
}

/// The upload's lines until `um r` checks the image: (its length, its entry). Not inlined, so its
/// 160 B line is off the stack before the module runs.
#[inline(never)]
fn upload_loop(api: &UmApi, check_power: fn(), want: usize) -> Option<(usize, usize)> {
    let mut line = [0u8; LINE_MAX];
    let mut line_n = 0usize;
    let mut up = (want, 0usize); // (the length `um b` asked for, the bytes written so far)
    let mut last = uptime::now32() / 10; // (100 us ticks -> ms)
    loop {
        check_power();
        let mut heard = false;
        match drain(&mut line, &mut line_n, &mut up, false, &mut heard) {
            Step::Cont => {}
            Step::Run(n, entry) => return Some((n, entry)),
            Step::Leave => return None,
        }
        let now = uptime::now32() / 10;
        if heard {
            last = now;
        } else if now.wrapping_sub(last) >= SESSION_IDLE_MS {
            con::puts("um idle");
            con::nl();
            return None;
        } else {
            (api.delay_us)(200);
        }
    }
}

/// One upload and run with the whole of `hal::arena` (`surf::run` calls it once `uv21_surf` has
/// returned). Returns when the module has run, or after SESSION_IDLE_MS with nothing on the line.
pub fn run_session(api: &UmApi, check_power: fn()) {
    let want = unsafe { core::mem::replace(&mut *core::ptr::addr_of_mut!(PENDING_WANT), 0) };
    if want == 0 {
        return;
    }
    unsafe { LINE_N = 0 }; // (the upload takes the whole arena, SURF's partial line with it)
    block().fill(0);
    con::puts("um ok b");
    con::nl();
    let Some((want, entry)) = upload_loop(api, check_power, want) else {
        return;
    };
    con::puts("um run");
    con::nl();
    run_image(api, 0, want, entry);
}

/// A module that came over the air (crate::sotto): its image at `off` in the arena, `len` bytes,
/// already checked there by uv21_sotto (mc_check: MC_READY). Runs it as one from the cable.
pub fn run_air(api: &UmApi, off: usize, len: usize) {
    let img = &block()[off..off + len];
    let entry = HDR + u16::from_le_bytes([img[6], img[7]]) as usize;
    if off + len + RAM_MIN > ROOM || img[..3] != MAGIC {
        return bad("air", off as u32);
    }
    con::puts("um run air");
    con::nl();
    run_image(api, off, len, entry);
}

/// Runs the checked image at `off` (its entry `entry` bytes in), its RAM the arena above it, and
/// says how it went (`um stk=`, `um end`)
fn run_image(api: &UmApi, off: usize, len: usize, entry: usize) {
    let ram_at = (off + len + 7) & !7;
    let base = block().as_mut_ptr();
    block()[ram_at..].fill(0);
    cortex_m::asm::dsb();
    cortex_m::asm::isb();
    // SAFETY: the image is whole, its tag checked under the radio's key, and its entry inside it
    let f: Entry = unsafe { core::mem::transmute((base as usize + off + entry) | 1) };
    let r = f(api, unsafe { base.add(ram_at) }, (ROOM - ram_at) as u32);
    con::puts("um"); // (its own line: hosts read `um end`'s number to the line's end)
    con::kv_hex("stk", stackprobe::spare(), 4);
    con::nl();
    con::puts("um end ");
    con::hex(r as u32, 8);
    con::nl();
}

fn hexval(c: u8) -> Option<u32> {
    match c {
        b'0'..=b'9' => Some((c - b'0') as u32),
        b'a'..=b'f' => Some((c - b'a' + 10) as u32),
        b'A'..=b'F' => Some((c - b'A' + 10) as u32),
        _ => None,
    }
}

fn num(t: &[u8]) -> Option<u32> {
    if t.is_empty() || t.len() > 8 {
        return None;
    }
    t.iter().try_fold(0u32, |v, &c| Some(v << 4 | hexval(c)?))
}


fn crc32(d: &[u8]) -> u32 {
    let mut crc = !0u32;
    for &b in d {
        crc ^= b as u32;
        for _ in 0..8 {
            crc = if crc & 1 != 0 { crc >> 1 ^ 0xEDB8_8320 } else { crc >> 1 };
        }
    }
    !crc
}

fn bad(what: &str, v: u32) {
    con::puts("um bad ");
    con::puts(what);
    con::kv_hex("at", v, 4);
    con::nl();
}

#[inline(never)] // (its 80 B decode buffer stays out of `handle`'s frame)
fn handle_write(a: Option<&[u8]>, b: Option<&[u8]>, c: Option<&[u8]>, up: &mut (usize, usize)) {
    let (off, data, crc) = match (a.and_then(num), b, c.and_then(num)) {
        (Some(o), Some(d), Some(k)) => (o as usize, d, k as u16),
        _ => return bad("line", 0),
    };
    let n = data.len() / 2;
    let (want, got) = *up;
    if data.len() % 2 != 0 || n == 0 || off != got || off + n > want {
        return bad("off", got as u32);
    }
    let mut buf = [0u8; LINE_MAX / 2];
    for i in 0..n {
        match (hexval(data[2 * i]), hexval(data[2 * i + 1])) {
            (Some(h), Some(l)) => buf[i] = (h << 4 | l) as u8,
            _ => return bad("hex", off as u32),
        }
    }
    if crc16_xmodem(&buf[..n]) != crc {
        return bad("crc", off as u32);
    }
    block()[off..off + n].copy_from_slice(&buf[..n]);
    up.1 = off + n;
    con::puts("um ok ");
    con::hex(off as u32, 4);
    con::nl();
}

/// Acts on one line. `up`: the upload's (length asked for, bytes written).
fn handle(line: &[u8], up: &mut (usize, usize), in_surf: bool) -> Step {
    let mut parts = line.split(|&c| c == b' ').filter(|p| !p.is_empty());
    if parts.next() != Some(b"um") {
        return Step::Cont;
    }
    let cmd = parts.next().unwrap_or(b"");
    let a = parts.next();
    let b = parts.next();
    let c = parts.next();
    match cmd {
        b"?" => {
            con::puts("um");
            con::kv_hex("abi", ABI as u32, 1);
            con::kv_hex("room", ROOM as u32, 4);
            con::kv_hex("stk", stackprobe::spare(), 4);
            con::nl();
        }
        b"b" => match a.and_then(num) {
            Some(n) if ((HDR + TAG) as u32..=(ROOM - RAM_MIN) as u32).contains(&n) => {
                if in_surf {
                    unsafe { PENDING_WANT = n as usize };
                    return Step::Leave;
                }
                block().fill(0);
                *up = (n as usize, 0);
                con::puts("um ok b");
                con::nl();
            }
            _ => bad("len", 0),
        },
        b"w" => handle_write(a, b, c, up),
        // [S12] the built-in sotto 1200 receiver: `um s HZ [S]`, both hex; only from SURF
        b"s" => match (a.and_then(num), b.map_or(Some(30), num)) {
            (Some(hz), Some(sec)) if in_surf && (136_000_000..=520_000_000).contains(&hz) && sec <= 600 => {
                request_sotto(hz, sec);
                con::puts("um ok s");
                con::nl();
                return Step::Leave;
            }
            _ => bad("sotto", 0),
        },
        b"r" => {
            let (want, got) = *up;
            if want == 0 || got != want {
                bad("short", got as u32);
                return Step::Cont;
            }
            let img = &block()[..want];
            if a.and_then(num) != Some(crc32(img)) {
                bad("crc32", want as u32);
                return Step::Cont;
            }
            let code = u16::from_le_bytes([img[4], img[5]]) as usize;
            let entry = u16::from_le_bytes([img[6], img[7]]) as usize;
            if HDR + code + TAG != want || want + RAM_MIN > ROOM {
                bad("header", want as u32);
                return Step::Cont;
            }
            let c = unsafe { mc_check(img.as_ptr(), want as u32, MAGIC.as_ptr(), LEVEL as u32) };
            if c != MC_READY {
                bad(match c { -4 => "tag", -5 => "key", -6 => "old", _ => "header" }, c as u32);
                return Step::Cont;
            }
            return Step::Run(want, HDR + entry);
        }
        _ => bad("cmd", 0),
    }
    Step::Cont
}
