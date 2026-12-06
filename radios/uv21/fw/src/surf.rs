//! UV-21 SURF, the port's main screen (Jeff, 2026-11-24): radios/uv21/surf/uv21_surf.c (MIT C,
//! built by build.rs) runs its own loop and reaches the radio through `UvApi`, filled here. The
//! main loop calls `run` at boot, and again if it ever returns: SURF is the only screen (port 14,
//! no VFO).

use crate::app::App;
use crate::board;
use at32f421_pac as pac;
use crate::device::display::Display;
use crate::device::keypad::{KeyEventKind, KeyId};
use crate::hal::{arena, con, delay, uptime};
use crate::ui::{font55, mono};
use cortex_m::peripheral::SYST;

/// radios/uv21/surf/uv21_surf.h's uv_api_t
#[repr(C)]
struct UvApi {
    fd_read: extern "C" fn(u8) -> u16,
    fd_write: extern "C" fn(u8, u16),
    tune: extern "C" fn(u32, i32),
    delay_us: extern "C" fn(u32),
    ms: extern "C" fn() -> u32,
    key: extern "C" fn() -> i32,
    speaker: extern "C" fn(i32),
    say: extern "C" fn(*const u8),
    fill: extern "C" fn(i32, i32, i32, i32, u16),
    text: extern "C" fn(i32, i32, *const u8, u16, u16, i32) -> i32,
    poll: extern "C" fn() -> i32,
    wake: extern "C" fn(u32, i32, i32),
    front_end: extern "C" fn(i32) -> i32,
    px_begin: extern "C" fn(i32, i32, i32, i32),
    px_put: extern "C" fn(*const u16, i32),
    px_end: extern "C" fn(),
    wake_hz: u32,
    start_hz: u32,
}

extern "C" {
    fn uv21_surf(api: *mut UvApi, state: *mut u8, room: u32) -> u32;
    fn uv21_surf_state_size() -> u32;
}

/// The CW wake's frequency (Jeff, 2026-11-24: "at this point on 440.850"); a long # in SURF
/// moves it, until the radio is switched off
const WAKE_HZ: u32 = 440_850_000;

/// SURF's state (uv21_surf_state_size(): about 3,120 B since AM FIX and CW, 2026-12-06, with
/// the history strip's 1,638 B and its columns' middles, 208 B)
/// and its remembered peaks (NPM = 128 x 8 B), 8-aligned, with a word or two to spare. The
/// start line says `surf ram need= room=`, and tests/test_uv21_surf.py fails if the room no
/// longer holds all 128 peaks, or leaves more than 64 B unused.
const STATE_WORDS: usize = 518;
const NPM: u32 = 128;
const _: () = assert!(STATE_WORDS * 8 + crate::umod::LINE_MAX <= arena::BYTES); // (umod's line on top)

/// What the callbacks reach while SURF runs: set by `run`, cleared after
struct Ctx {
    app: *mut App<'static>,
    syst: *mut SYST,
    display: *mut Display<'static>,
    t_house: u32,
    t_alive: u32,
}

static mut CTX: Option<Ctx> = None;
static mut WAKE: u32 = WAKE_HZ;
/// SURF's api while it runs, for its wake frequency (api.wake_hz, which a long MENU moves)
static mut API_P: *const UvApi = core::ptr::null();

fn wake_now() -> u32 {
    unsafe {
        if API_P.is_null() {
            WAKE
        } else {
            core::ptr::read_volatile(core::ptr::addr_of!((*API_P).wake_hz))
        }
    }
}

fn ctx() -> &'static mut Ctx {
    unsafe { (*core::ptr::addr_of_mut!(CTX)).as_mut().unwrap() }
}
fn app() -> &'static mut App<'static> {
    unsafe { &mut *ctx().app }
}
fn syst() -> &'static mut SYST {
    unsafe { &mut *ctx().syst }
}
fn display() -> &'static mut Display<'static> {
    unsafe { &mut *ctx().display }
}

extern "C" fn fd_read(reg: u8) -> u16 {
    let s = syst();
    app().radio_mut().fd6818.reg_read(s, reg)
}

extern "C" fn fd_write(reg: u8, v: u16) {
    let s = syst();
    app().radio_mut().fd6818.reg_write(s, reg, v);
}

extern "C" fn tune(hz: u32, wide: i32) {
    let s = syst();
    app().radio_mut().retune_rx(s, hz, wide != 0);
}

/// board/rxpath.rs: the receive band switch's mode, stepped by `step`; the next tune applies it
extern "C" fn front_end(step: i32) -> i32 {
    let m = board::rx_path_mode();
    if step != 0 {
        let n = ((m as i32 + step).rem_euclid(board::RX_PATH_MODES as i32)) as u8;
        board::set_rx_path_mode(n);
        let s = syst();
        app().radio_mut().fd6818.set_rf_gpio56(s, board::rx_path_rf_gpio56(n));
        return n as i32;
    }
    m as i32
}

extern "C" fn delay_us(us: u32) {
    delay::us(syst(), us);
}

extern "C" fn ticks() -> u32 {
    uptime::now32()
}

/// c/common/radio_api.h's fd_write: the driver masks the transmitter's enables out of the write
/// (fd6818b.rs), so nothing is refused and the answer is always 0
extern "C" fn mod_fd_write(reg: u8, v: u16) -> i32 {
    fd_write(reg, v);
    0
}

/// where SURF listens again once the module returns: c/common/radio_api.h's rx_hz, the K6's
/// "frequency the pager listens on". Set by `run` before the module session; a module's tune
/// doesn't move it
static mut MOD_HOME_HZ: u32 = 0;

extern "C" fn rx_hz() -> u32 {
    unsafe { MOD_HOME_HZ }
}

extern "C" fn ms() -> u32 {
    uptime::now32() / 10
}

/// uv21_surf.h's key codes; UP and DOWN on the press and its repeats (their release is no key)
fn code(key: KeyId) -> i32 {
    (match key {
        KeyId::Digit0 => b'0',
        KeyId::Digit1 => b'1',
        KeyId::Digit2 => b'2',
        KeyId::Digit3 => b'3',
        KeyId::Digit4 => b'4',
        KeyId::Digit5 => b'5',
        KeyId::Digit6 => b'6',
        KeyId::Digit7 => b'7',
        KeyId::Digit8 => b'8',
        KeyId::Digit9 => b'9',
        KeyId::Asterisk => b'*',
        KeyId::Pound => b'#',
        KeyId::Menu => b'M',
        KeyId::Exit => b'X',
        KeyId::Up => b'U',
        KeyId::Down => b'D',
        KeyId::Vm => b'V',
        KeyId::Ab => b'W',
        KeyId::Side1 => b'A', // top side key: the next peak up
        KeyId::Side2 => b'N', // middle: the next band
        KeyId::Band => b'B',  // bottom: the next peak down
    }) as i32
}

/// [S12] how long a long 0 listens for a sotto 1200 message on the wake's frequency (time to put
/// the radio down and start the sender, with the cable out for a speaker check)
const SOTTO_LISTEN_S: u32 = 60;

extern "C" fn key() -> i32 {
    let s = syst();
    while let Some(ev) = app().surf_key_event(s) {
        // [S12] a long 0: listen for sotto 1200 where the wake listens (440.850, or where a long
        // MENU moved it), and play what comes; SURF leaves at its next poll and comes back after
        if ev.key == KeyId::Digit0 && matches!(ev.kind, KeyEventKind::Long) {
            crate::umod::request_sotto(wake_now(), SOTTO_LISTEN_S);
            continue;
        }
        let ud = matches!(ev.key, KeyId::Up | KeyId::Down);
        match ev.kind {
            KeyEventKind::Press | KeyEventKind::Repeat if ud => return code(ev.key),
            KeyEventKind::Single if !ud => return code(ev.key),
            KeyEventKind::Long if !ud => return code(ev.key) | 0x80,
            _ => {}
        }
    }
    0
}

extern "C" fn speaker(on: i32) {
    app().radio_mut().set_speaker(on != 0);
}

/// a C string, at most 64 bytes of it
fn cstr<'a>(p: *const u8) -> &'a str {
    let mut n = 0;
    unsafe {
        while n < 64 && *p.add(n) != 0 {
            n += 1;
        }
        core::str::from_utf8(core::slice::from_raw_parts(p, n)).unwrap_or("?")
    }
}

extern "C" fn say(line: *const u8) {
    con::puts(cstr(line));
    con::nl();
}

extern "C" fn fill(x: i32, y: i32, w: i32, h: i32, c: u16) {
    if w <= 0 || h <= 0 {
        return;
    }
    display().as_draw_target().fill_rect(x, y, w, h, c);
}

/// a block of pixels in one window (uv21_surf.h): SURF's history strip; SURF keeps it on screen
extern "C" fn px_begin(x: i32, y: i32, w: i32, h: i32) {
    if x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > 128 || y + h > 160 {
        return;
    }
    display().as_draw_target().begin(x as u16, y as u16, w as u16, h as u16);
}

extern "C" fn px_put(px: *const u16, n: i32) {
    if px.is_null() || n <= 0 {
        return;
    }
    let s = unsafe { core::slice::from_raw_parts(px, n as usize) };
    display().as_draw_target().stream(s);
}

extern "C" fn px_end() {
    display().as_draw_target().end();
}

extern "C" fn text(x: i32, y: i32, s: *const u8, fg: u16, bg: u16, font: i32) -> i32 {
    let s = cstr(s);
    let lcd = display().as_draw_target();
    if font == 0 {
        return font55::draw(lcd, x, y, s, fg, bg);
    }
    mono::draw(lcd, x, y, s, fg, bg, font)
}

/// what a RAM module reaches (umod.rs): SURF's own callbacks. The module runs from `run` after
/// `uv21_surf` has returned (the arena is SURF's state too), with the context still set
static UM_API: crate::umod::UmApi = crate::umod::UmApi {
    abi: crate::umod::ABI,
    level: crate::umod::LEVEL,
    say,
    ticks,
    fd_read,
    fd_write: mod_fd_write,
    delay_us,
    tune,
    rx_hz,
    ms,
    front_end,
};

/// the main loop's housekeeping while SURF runs: the power switch (off for 200 ms straight, as
/// main.rs's check_power_off), and every 50 ms the battery and the backlight; the alive line
/// every 10 s, so the bench's logger sees the image running
fn check_power_off() {
    let dp = unsafe { pac::Peripherals::steal() };
    let gpiob = &dp.gpiob;
    if board::read_power_key(gpiob) {
        for _ in 0..10 {
            delay::ms(syst(), 20);
            if !board::read_power_key(gpiob) {
                return;
            }
        }
        let s = syst();
        app().radio_mut().rf_off(s);
        board::set_power_latch(&dp.gpiof, false);
        loop {
            cortex_m::asm::wfi();
        }
    }
}

/// [S12] the sotto receiver's screen state as last drawn (-1: none yet), and whether it was armed
/// for a bench check (`um s HZ 0`: no timeout, with the prompt that says how to start it)
static mut SOTTO_STATE: i32 = -1;
static mut SOTTO_ARMED: bool = false;

fn hex8(v: u32, out: &mut [u8; 8]) -> &str {
    for (i, o) in out.iter_mut().enumerate() {
        *o = b"0123456789ABCDEF"[(v >> (28 - 4 * i)) as usize & 15];
    }
    core::str::from_utf8(out).unwrap_or("?")
}

/// a count below 1000, for the screen
fn dec3(v: u32, out: &mut [u8; 3]) -> &str {
    let v = v.min(999);
    out.copy_from_slice(&[b'0' + (v / 100) as u8, b'0' + (v / 10 % 10) as u8, b'0' + (v % 10) as u8]);
    core::str::from_utf8(out).unwrap_or("?")
}

/// [S12] housekeeping while the sotto receiver runs: the power switch (it was dead here until
/// 2026-11-30), EXIT to leave, the backlight held on, and the screen when the state changes
extern "C" fn sotto_hook(state: i32, good: u32, pk: u32, pcm: u32, late: u32) -> i32 {
    check_power_off();
    let dp = unsafe { pac::Peripherals::steal() };
    board::set_lcd_backlight(&dp.gpioa, true);
    let s = syst();
    while let Some(ev) = app().surf_key_event(s) {
        if ev.key == KeyId::Exit && matches!(ev.kind, KeyEventKind::Single | KeyEventKind::Long) {
            return 1;
        }
    }
    // the alive line goes on while it waits (the battery monitor reads it), not during a message:
    // the console write would hold the receiver up
    let (c, now) = (ctx(), ms());
    if state == 0 && now.wrapping_sub(c.t_alive) >= 10_000 {
        c.t_alive = now;
        con::puts("alive sotto");
        con::kv_hex("s", now / 1000, 4);
        kv_battery();
        con::nl();
    }
    if state == unsafe { SOTTO_STATE } {
        return 0;
    }
    unsafe { SOTTO_STATE = state };
    let lcd = display().as_draw_target();
    lcd.fill_rect(0, 0, 128, 160, 0x0000);
    font55::draw(lcd, 2, 3, "SOTTO RX", 0xFFE0, 0x0000);
    let word = match state {
        0 => "READY",
        1 => "RECEIVING",
        2 => "PLAYING",
        _ => "PLAYED",
    };
    font55::draw(lcd, 2, 20, word, 0x07E0, 0x0000);
    if state == 0 && unsafe { SOTTO_ARMED } {
        font55::draw(lcd, 2, 40, "UNPLUG THE CABLE", 0xFFFF, 0x0000);
        font55::draw(lcd, 2, 52, "GO: KEY AN HT 2-5 S", 0xFFFF, 0x0000);
        font55::draw(lcd, 2, 64, "ON 440.850 (DTMF 1)", 0xFFFF, 0x0000);
    }
    if state == 3 {
        let (mut a, mut b, mut c, mut h) = ([0u8; 3], [0u8; 3], [0u8; 3], [0u8; 8]);
        font55::draw(lcd, 2, 40, "GOOD", 0xFFFF, 0x0000);
        font55::draw(lcd, 40, 40, dec3(good, &mut a), 0xFFFF, 0x0000);
        font55::draw(lcd, 64, 40, "OF", 0xFFFF, 0x0000);
        font55::draw(lcd, 84, 40, dec3(pk, &mut b), 0xFFFF, 0x0000);
        font55::draw(lcd, 2, 52, "LATE", 0xFFFF, 0x0000);
        font55::draw(lcd, 40, 52, dec3(late, &mut c), 0xFFFF, 0x0000);
        font55::draw(lcd, 2, 64, "PCM", 0xFFFF, 0x0000);
        font55::draw(lcd, 40, 64, hex8(pcm, &mut h), 0xFFFF, 0x0000);
    }
    font55::draw(lcd, 2, 150, "EXIT LEAVES", 0xFFFF, 0x0000);
    0
}

/// the battery on an alive line, for the bench's battery monitor: the ADC's counts (no volts: this
/// board's divider has not been measured) and the bars the radio's own thresholds give
fn kv_battery() {
    let a = app();
    con::kv_dec("bat_adc", a.radio_mut().read_battery_raw() as u32);
    a.poll_battery();
    con::kv_dec("bars", a.battery_bars() as u32);
}

extern "C" fn poll() -> i32 {
    let dp = unsafe { pac::Peripherals::steal() };
    check_power_off();
    if crate::umod::service() || crate::umod::sotto_requested() {
        return 1; // leave SURF: `run` hands the arena to umod::run_session or crate::sotto
    }
    let now = ms();
    let c = ctx();
    if now.wrapping_sub(c.t_house) >= 50 {
        c.t_house = now;
        let a = app();
        a.poll_battery();
        a.poll_backlight();
        board::set_lcd_backlight(&dp.gpioa, a.backlight_should_be_on());
    }
    if now.wrapping_sub(c.t_alive) >= 10_000 {
        c.t_alive = now;
        con::puts("alive surf");
        con::kv_hex("s", now / 1000, 4);
        con::kv_hex("stk", crate::hal::stackprobe::spare(), 4);
        kv_battery();
        con::nl();
        crate::sotto::say_last();
    }
    0
}

extern "C" fn wake(hz: u32, dbm: i32, floor: i32) {
    // the line for the bench, and SURF shows WAKE HEARD. ([S12] tried: a wake starting a sotto
    // listen. SURF's state shares the arena with the receiver, so every wake (any carrier on
    // 440.850, the K6 bench's daily traffic) restarted SURF and dropped its keys; a long 0 does it)
    con::puts("uv21 wake");
    con::kv_hex("hz", hz, 8);
    con::kv_hex("dbm", dbm as u32 & 0xFFFF, 4);
    con::kv_hex("floor", floor as u32 & 0xFFFF, 4);
    con::nl();
}

/// SURF until its housekeeping asks to leave; returns its last listening frequency (0 if it
/// couldn't run)
pub fn run(app: &mut App<'_>, syst: &mut SYST, display: &mut Display<'_>, start_hz: u32) -> u32 {
    let now = ms();
    unsafe {
        CTX = Some(Ctx {
            app: app as *mut App<'_> as *mut App<'static>,
            syst,
            display: display as *mut Display<'_> as *mut Display<'static>,
            t_house: now,
            t_alive: now,
        });
    }
    let mut api = UvApi {
        fd_read,
        fd_write,
        tune,
        delay_us,
        ms,
        key,
        speaker,
        say,
        fill,
        text,
        poll,
        wake,
        front_end,
        px_begin,
        px_put,
        px_end,
        wake_hz: unsafe { WAKE },
        start_hz,
    };
    let room = (STATE_WORDS * 8) as u32;
    let need = unsafe { uv21_surf_state_size() };
    con::puts("surf ram");
    con::kv_hex("need", need + 8 * NPM, 4);
    con::kv_hex("room", room, 4);
    con::nl();
    let cen = if need + 8 * 16 > room {
        con::puts("surf no room");
        con::kv_hex("need", need, 4);
        con::nl();
        0
    } else {
        // one raw pointer for both SURF and wake_now (C writes api.wake_hz through it while
        // key() may read it), so no Rust reference to api is alive meanwhile
        let api_p: *mut UvApi = &mut api;
        unsafe {
            API_P = api_p;
            let c = uv21_surf(api_p, arena::base(), room);
            API_P = core::ptr::null();
            c
        }
    };
    if crate::umod::pending() {
        unsafe { MOD_HOME_HZ = if cen != 0 { cen } else { start_hz } };
        crate::umod::run_session(&UM_API, check_power_off);
    }
    if let Some((hz, listen_s)) = crate::umod::take_sotto() {
        unsafe { MOD_HOME_HZ = if cen != 0 { cen } else { start_hz } };
        unsafe {
            SOTTO_STATE = -1;
            SOTTO_ARMED = listen_s == 0;
        }
        // SURF switches the speaker amplifier (PB2) off as it leaves: playback needs it on
        app.radio_mut().set_speaker(true);
        crate::sotto::run(&UM_API, hz, listen_s, sotto_hook);
        app.radio_mut().set_speaker(false);
    }
    unsafe {
        WAKE = api.wake_hz;
        CTX = None;
    }
    cen
}
